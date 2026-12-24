#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""nova-watch against the host nova-bridge-host: pair with the code from stdin,
store the credential owner-only, print events as JSON lines (a second client's
device.connected / session.started / session.ended / device.disconnected), log in
from the stored credential, refuse unsafe stores, exit 0 on SIGINT, and never
print the device secret.

usage: test_watch_tool.py NOVA_BRIDGE_HOST NOVA_WATCH
"""
import json
import os
import queue
import re
import signal
import subprocess
import sys
import tempfile
import threading
import time

TIMEOUT = 10


class Proc:
    def __init__(self, args, stdin=None):
        self.p = subprocess.Popen(args, stdin=stdin, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.out, self.err = [], []
        self.q = queue.Queue()
        for stream, lines in ((self.p.stdout, self.out), (self.p.stderr, self.err)):
            threading.Thread(target=self._read, args=(stream, lines), daemon=True).start()

    def _read(self, stream, lines):
        for line in stream:
            lines.append(line.rstrip("\n"))
            self.q.put(line)

    def wait_for(self, pattern, lines):
        deadline = time.time() + TIMEOUT
        while time.time() < deadline:
            for line in list(lines):
                m = re.search(pattern, line)
                if m:
                    return m
            time.sleep(0.05)
        raise AssertionError(f"timed out waiting for {pattern!r}; stdout={self.out} stderr={self.err}")

    def interrupt(self):
        self.p.send_signal(signal.SIGINT)
        return self.p.wait(timeout=TIMEOUT)


def events(watcher):
    return [json.loads(line) for line in watcher.out]


def wait_events(watcher, names):
    deadline = time.time() + TIMEOUT
    while time.time() < deadline:
        got = [e["event"] for e in events(watcher)]
        if all(n in got for n in names):
            return
        time.sleep(0.05)
    raise AssertionError(f"events {names} not all seen; got {[e['event'] for e in events(watcher)]}")


def main():
    bridge_bin, watch_bin = sys.argv[1], sys.argv[2]
    with tempfile.TemporaryDirectory() as tmp:
        store = os.path.join(tmp, "cred.json")
        bridge = Proc([bridge_bin, "--port", "0", "--data-dir", os.path.join(tmp, "data")])
        try:
            port = bridge.wait_for(r"listening on port (\d+)", bridge.out).group(1)
            common = ["--host", "127.0.0.1", "--port", port, "--store", store]

            a = Proc([watch_bin, *common, "--pair"], stdin=subprocess.PIPE)
            code = bridge.wait_for(r"PAIRING CODE for 'nova-watch': (\d{6})", bridge.out).group(1)
            a.p.stdin.write(code + "\n")
            a.p.stdin.flush()
            a.wait_for(r"watching all events", a.err)
            assert os.stat(store).st_mode & 0o777 == 0o600, oct(os.stat(store).st_mode)
            with open(store) as f:
                cred = json.load(f)
            secret = cred["device_secret"]

            # A second client on the same device: its session is seen by the first.
            b = Proc([watch_bin, *common])
            b.wait_for(r"watching all events", b.err)
            assert b.interrupt() == 0
            wait_events(a, ["device.connected", "session.started", "session.ended", "device.disconnected"])
            evs = [e for e in events(a) if e["event"].startswith(("session.", "device."))]
            assert [e["event"] for e in evs] == ["device.connected", "session.started", "session.ended",
                                                 "device.disconnected"], evs
            assert evs[1]["payload"]["session_id"] == evs[2]["payload"]["session_id"]
            assert all(e["payload"]["device_id"] == cred["device_id"] for e in evs)
            assert all({"event", "event_id", "ts", "seq", "source", "payload"} <= e.keys() for e in events(a))

            # Unsafe uses are refused without touching the store.
            again = subprocess.run([watch_bin, *common, "--pair"], capture_output=True, text=True, timeout=TIMEOUT)
            assert again.returncode != 0 and "already exists" in again.stderr, again
            open_store = os.path.join(tmp, "open.json")
            with open(open_store, "w") as f:
                json.dump(cred, f)
            os.chmod(open_store, 0o644)
            loose = subprocess.run([watch_bin, "--host", "127.0.0.1", "--port", port, "--store", open_store],
                                   capture_output=True, text=True, timeout=TIMEOUT)
            assert loose.returncode != 0 and "chmod 600" in loose.stderr, loose

            assert a.interrupt() == 0
            for text in a.out + a.err + b.out + b.err + [again.stdout, again.stderr, loose.stdout, loose.stderr]:
                assert secret not in text and code not in text, "secret or pairing code printed"
        finally:
            bridge.p.send_signal(signal.SIGINT)
            bridge.p.wait(timeout=TIMEOUT)

        # The payload loader's connection is closed: the code is on the (simulated) screen, and the prompt says so.
        os.remove(store)
        bridge = Proc([bridge_bin, "--port", "0", "--data-dir", os.path.join(tmp, "data"), "--output-closed"])
        try:
            port = bridge.wait_for(r"listening on port (\d+)", bridge.out).group(1)
            c = Proc([watch_bin, "--host", "127.0.0.1", "--port", port, "--store", store, "--pair"], stdin=subprocess.PIPE)
            code = bridge.wait_for(r"SIMULATED SCREEN: for 'nova-watch': PAIRING CODE (\d{6})", bridge.out).group(1)
            c.p.stdin.write(code + "\n")
            c.p.stdin.flush()
            c.wait_for(r"watching all events", c.err)
            assert any("shown on the TV" in line for line in c.err), c.err
            assert c.interrupt() == 0
        finally:
            bridge.p.send_signal(signal.SIGINT)
            bridge.p.wait(timeout=TIMEOUT)
    print("nova-watch: all checks passed")


if __name__ == "__main__":
    main()
