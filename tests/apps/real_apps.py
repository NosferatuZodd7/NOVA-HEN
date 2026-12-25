#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The PC app's and the TV app's own NOVA code on one nova-bridge-host (simulated platform, no console).

real_apps.py BRIDGE_HOST BRIDGE_HOST_NEXT PC_APP TV_COMMAND...

TV_COMMAND runs TvAppTest (see TvAppTest.kt); the Gradle call is in ci.yml. Each app reaches NOVA through a relay of its
own, so that the network of one can go without the other noticing. test_two_apps.cpp does the same with NOVA-SDK's clients.
"""
import atexit, os, pathlib, queue, select, socket, subprocess, sys, tempfile, threading

children = []
atexit.register(lambda: [child.kill() for child in children if child.poll() is None])


def run(command, **how):
    children.append(subprocess.Popen(command, **how))
    return children[-1]


FIXTURE = pathlib.Path(__file__).resolve().parents[2] / "fixtures/host/default.json"


class Nova:
    def __init__(self, program, data, port=0):
        self.process = run([program, "--data-dir", data, "--port", str(port), "--fixtures", str(FIXTURE), "--notify", "--disk-space"],
                           stdout=subprocess.PIPE, text=True)
        self.lines = queue.Queue()
        threading.Thread(target=lambda: [self.lines.put(line.rstrip("\n")) for line in self.process.stdout], daemon=True).start()
        self.port = int(self.says("listening on port ").split("on port ")[1].split()[0])

    def says(self, part, seconds=10):
        while True:
            line = self.lines.get(timeout=seconds)
            if part in line:
                return line

    def stop(self):
        self.process.terminate()
        assert self.process.wait(20) == 0


class Relay:
    """Between one app and NOVA. While it is down nothing gets through; `met` counts the times the app connected."""

    def __init__(self, port):
        self.to, self.open, self.down, self.met = port, [], False, 0
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            app = self.listener.accept()[0]
            self.met += 1
            if self.down:
                app.close()
                continue
            try:
                nova = socket.create_connection(("127.0.0.1", self.to), 5)
            except OSError:
                app.close()
                continue
            self.open += [app, nova]
            threading.Thread(target=self._carry, args=(app, nova), daemon=True).start()

    @staticmethod
    def _carry(app, nova):
        try:
            while True:
                for side in select.select([app, nova], [], [])[0]:
                    data = side.recv(65536)
                    if not data:
                        return
                    (nova if side is app else app).sendall(data)
        except (OSError, ValueError):
            pass
        finally:
            for side in (app, nova):
                side.close()

    def cut(self):
        self.down = True
        for side in self.open:
            try:
                side.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        self.open = []


class App:
    def __init__(self, name, start):
        self.name = name
        self.reader, self.writer, self.process = start()

    def do(self, command):
        self.writer.write(command + "\n")
        self.writer.flush()
        answer = self.reader.readline().strip()
        print(f"  {self.name}: {command.split()[0]} -> {answer}", flush=True)
        return answer

    def ok(self, command):
        answer = self.do(command)
        assert answer.startswith("ok"), f"{self.name}, {command}: {answer}"
        return answer[3:]

    def pair(self, nova):
        self.ok("pair")
        device = self.ok("code " + nova.says("PAIRING CODE for ").rsplit(": ", 1)[1])
        self.ok("login")
        return device


def main(bridge, bridge_next, pc_program, *tv_command):
    with tempfile.TemporaryDirectory() as folder:
        nova = Nova(bridge, folder + "/nova")
        pc_way, tv_way = Relay(nova.port), Relay(nova.port)

        def start_pc():
            process = run([pc_program, folder + "/pc.json", str(pc_way.port)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
            return process.stdout, process.stdin, process

        pc = App("PC", start_pc)
        script = socket.create_server(("127.0.0.1", 0))
        script.settimeout(1)
        tv_process = run(tv_command, stdout=sys.stderr,
                         env={**os.environ, "NOVA_REAL_APPS_SCRIPT": str(script.getsockname()[1]), "NOVA_REAL_APPS_PORT": str(tv_way.port)})
        while True:  # Gradle builds the TV app's code first
            assert tv_process.poll() is None, "the TV app's code did not run"
            try:
                tv_files = script.accept()[0].makefile("rw")
                break
            except TimeoutError:
                pass
        tv = App("TV", lambda: (tv_files, tv_files, tv_process))

        def both_work(notices=False):  # these are few a minute (PROTOCOL.md §10.3)
            assert pc.ok("disk") == tv.ok("disk") != "nothing"
            if not notices:
                return
            for app, says in ((pc, "NOVA (OrbisLink): Install finished."), (tv, "NOVA (OrbisLink TV): Ready")):
                app.ok("notice")
                assert says in nova.says("SIMULATED SCREEN: ")

        print("both pair, and work at the same time")
        assert pc.pair(nova) != tv.pair(nova)
        both_work(notices=True)

        print("one loses the network: the other goes on, and it comes back without a code")
        for cut, way, other, other_way in ((tv, tv_way, pc, pc_way), (pc, pc_way, tv, tv_way)):
            both_work()  # the PC app closes its connection after some of what it does: here both are open
            met = other_way.met
            way.cut()
            assert cut.do("login").startswith("error TRANSPORT_ERROR")
            other.ok("disk")
            assert other_way.met == met, f"{other.name} had to connect again"
            way.down = False
            cut.ok("login")
            both_work()

        print("the PC app closes for good, and opens again")
        pc.process.kill()
        tv.ok("disk")
        pc = App("PC", start_pc)
        pc.ok("login")
        both_work()

        print("NOVA starts again, then another version of it: nobody needs a code")
        first = tv.ok("login")
        for program in (bridge, bridge_next):
            nova.stop()
            tv.ok("gone")
            nova = Nova(program, folder + "/nova", nova.port)
            pc.ok("login")
            assert (tv.ok("login") == first) == (program == bridge)
            both_work(notices=True)

        print("the TV app is forgotten: the PC goes on")
        both_work()
        met = pc_way.met
        tv.ok("forget")
        assert tv.do("login").startswith("error UNAUTHENTICATED")
        pc.ok("disk")
        assert pc_way.met == met, "PC had to connect again"

        tv_files.close()
        assert tv_process.wait(120) == 0
        pc.writer.close()
        assert pc.process.wait(10) == 0
        nova.stop()
    print("ok")


if __name__ == "__main__":
    main(*sys.argv[1:])
