#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""nova-watch.exe on Windows against NOVA-SDK's nova-mock-bridge: pair with the
code from stdin, keep the credential encrypted with DPAPI (the store is not
readable JSON and does not hold the device secret in clear), print a second
client's device.connected / session.started / session.ended /
device.disconnected as JSON lines, log in from the stored credential, refuse
--pair over an existing store and a store this account cannot decrypt, and
never print the pairing code.

usage: test_watch_tool_windows.py NOVA_MOCK_BRIDGE NOVA_WATCH
"""
import json
import os
import re
import subprocess
import sys
import tempfile
import threading
import time

TIMEOUT = 15


class Proc:
    def __init__(self, args, stdin=None):
        self.p = subprocess.Popen(args, stdin=stdin, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.out, self.err = [], []
        for stream, lines in ((self.p.stdout, self.out), (self.p.stderr, self.err)):
            threading.Thread(target=self._read, args=(stream, lines), daemon=True).start()

    def _read(self, stream, lines):
        for line in stream:
            lines.append(line.rstrip("\n"))

    def wait_for(self, pattern, lines):
        deadline = time.time() + TIMEOUT
        while time.time() < deadline:
            for line in list(lines):
                m = re.search(pattern, line)
                if m:
                    return m
            time.sleep(0.05)
        raise AssertionError(f"timed out waiting for {pattern!r}; stdout={self.out} stderr={self.err}")

    def stop(self):
        self.p.terminate()  # Windows has no SIGINT for a child; the Bridge sees the connection drop
        self.p.wait(timeout=TIMEOUT)


def events(watcher):
    return [json.loads(line) for line in list(watcher.out)]


def main():
    bridge_bin, watch_bin = sys.argv[1], sys.argv[2]
    with tempfile.TemporaryDirectory() as tmp:
        store = os.path.join(tmp, "cred.bin")
        bridge = Proc([bridge_bin, "--port", "0"])
        a = b = None
        try:
            port = bridge.wait_for(r":(\d+)/nova/v1", bridge.out).group(1)
            common = ["--host", "127.0.0.1", "--port", port, "--store", store]

            a = Proc([watch_bin, *common, "--pair"], stdin=subprocess.PIPE)
            code = bridge.wait_for(r'PAIRING CODE for "nova-watch": (\d{6})', bridge.out).group(1)
            a.p.stdin.write(code + "\n")
            a.p.stdin.flush()
            a.wait_for(r"watching all events", a.err)
            device_id = a.wait_for(r"paired as (\S+);", a.err).group(1)

            raw = open(store, "rb").read()
            assert raw and b"device_secret" not in raw and device_id.encode() not in raw, "store is not encrypted"
            try:
                json.loads(raw)
                raise AssertionError("store is readable JSON")
            except ValueError:
                pass

            # A second client logs in from the stored credential; the first sees its session.
            b = Proc([watch_bin, *common])
            b.wait_for(r"watching all events", b.err)
            b.stop()
            names = ["device.connected", "session.started", "session.ended", "device.disconnected"]
            deadline = time.time() + TIMEOUT
            while time.time() < deadline and not all(n in [e["event"] for e in events(a)] for n in names):
                time.sleep(0.05)
            got = [e for e in events(a) if e["event"] in names]
            assert [e["event"] for e in got] == names, got
            assert all(e["payload"]["device_id"] == device_id for e in got), got
            assert all({"event", "event_id", "ts", "seq", "source", "payload"} <= e.keys() for e in events(a))

            again = subprocess.run([watch_bin, *common, "--pair"], capture_output=True, text=True, timeout=TIMEOUT)
            assert again.returncode != 0 and "already exists" in again.stderr, again
            plain = os.path.join(tmp, "plain.json")
            with open(plain, "w") as f:
                json.dump({"device_id": device_id, "device_secret": "00" * 32}, f)
            refused = subprocess.run([watch_bin, "--host", "127.0.0.1", "--port", port, "--store", plain],
                                     capture_output=True, text=True, timeout=TIMEOUT)
            assert refused.returncode != 0 and "cannot be decrypted" in refused.stderr, refused

            a.stop()
            for text in a.out + a.err + b.out + b.err + [again.stdout, again.stderr, refused.stdout, refused.stderr]:
                assert code not in text, "pairing code printed"
        finally:
            for p in (a, b):
                if p and p.p.poll() is None:
                    p.stop()
            bridge.stop()
    print("nova-watch (Windows): all checks passed")


if __name__ == "__main__":
    main()
