#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/release/make-release.sh with made-up ELF files, in a temporary copy of the repository's release inputs and a
made-up NOVA-SDK checkout: the manifest of a good run matches the files, and bad inputs are refused. Also: the
workflows name the NOVA-SDK commit CMakeLists.txt pins, and release.yml publishes every assembled file.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
VERSION = re.search(r"^project\(nova-hen VERSION (\S+)", (REPO / "CMakeLists.txt").read_text(), re.M)[1]
TAG = f"v{VERSION}-dev.1"
VERSION_HPP = "protocol/include/nova/protocol/version.hpp"


def git(cwd, *args):
    return subprocess.run(["git", "-c", "user.name=test", "-c", "user.email=test", "-c", "commit.gpgsign=false", *args],
                          cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()


def commit(repo, files):
    for name, text in files.items():
        (repo / name).parent.mkdir(parents=True, exist_ok=True)
        (repo / name).write_text(text)
    if not (repo / ".git").exists():
        git(repo, "init", "-q")
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "-m", "test")
    return git(repo, "rev-parse", "HEAD")


class MakeRelease(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)
        self.sdk, self.root, self.elfs, self.out = (self.tmp / d for d in ("sdk", "root", "elfs", "out"))
        self.sdk_commit = commit(self.sdk, {
            VERSION_HPP: 'inline constexpr std::string_view kProtocolVersion = "1.7";\n',
            "LICENSE": "sdk licence\n", "third_party/nlohmann/LICENSE.MIT": "json licence\n"})
        shutil.copytree(REPO / "tools/release", self.root / "tools/release")
        cmake = re.sub(r'(set\(NOVA_SDK_COMMIT ")[0-9a-f]{40}', rf"\g<1>{self.sdk_commit}",
                       (REPO / "CMakeLists.txt").read_text())
        self.commit = commit(self.root, {"CMakeLists.txt": cmake, "LICENSE": "l\n", "THIRD_PARTY_NOTICES.md": "n\n"})
        self.elfs.mkdir()
        self.data = {"ps4": b"\x7fELF" + b"4" * 100, "ps5": b"\x7fELF" + b"5" * 250}
        for c, data in self.data.items():
            self.write_elf(c, data)

    def write_elf(self, c, data):
        name = f"nova-hen-{c}.elf"
        (self.elfs / name).write_bytes(data)
        (self.elfs / f"{name}.sha256").write_text(f"{hashlib.sha256(data).hexdigest()}  {name}\n")

    def run_script(self, tag=TAG, **env):
        env = {"PATH": os.environ["PATH"], "GITHUB_SHA": self.commit, "GITHUB_REF_TYPE": "tag", **env}
        return subprocess.run(["bash", str(self.root / "tools/release/make-release.sh"), tag, str(self.elfs),
                               str(self.sdk), str(self.out)], env=env, capture_output=True, text=True)

    def refused(self, message, **kw):
        r = self.run_script(**kw)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn(message, r.stderr)
        self.assertFalse((self.out / "nova-hen-manifest.json").exists())

    def test_good_run(self):
        r = self.run_script()
        self.assertEqual(r.returncode, 0, r.stderr)
        files = {}
        for c, data in self.data.items():
            name = f"nova-hen-{c}.elf"
            self.assertEqual((self.out / name).read_bytes(), data)
            files[c] = {"name": name, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        self.assertEqual(json.loads((self.out / "nova-hen-manifest.json").read_text()), {
            "schema": 1, "name": "nova-hen", "tag": TAG, "version": VERSION, "commit": self.commit,
            "nova_sdk": {"commit": self.sdk_commit, "protocol": "1.7"}, "files": files})
        self.assertIn("nova-hen-manifest.json", (self.out / "notes.md").read_text())
        workflow = (REPO / ".github/workflows/release.yml").read_text()
        for f in self.out.iterdir():
            if f.name != "notes.md":
                self.assertRegex(workflow, rf"\bdist/{re.escape(f.name)}[\s]")

    def test_tags(self):
        for tag in (f"v{VERSION}", f"v{VERSION}-test.1", f"v{VERSION}-dev.0", f"v{VERSION}-dev.1x", f"{VERSION}-dev.1",
                    "v99.0.0-dev.1", f"v{VERSION}-dry-run"):
            with self.subTest(tag):
                self.refused("is not v", tag=tag)
        self.assertEqual(self.run_script(f"v{VERSION}-dry-run", GITHUB_REF_TYPE="branch").returncode, 0)

    def test_wrong_commits(self):
        self.refused("is not at GITHUB_SHA", GITHUB_SHA="0" * 40)
        commit(self.sdk, {"new": "x"})
        self.refused("is not at NOVA_SDK_COMMIT")

    def test_no_protocol_version(self):
        (self.sdk / VERSION_HPP).write_text('kProtocolVersion = "one";\n')
        self.refused("no kProtocolVersion")

    def test_changed_elf(self):
        with open(self.elfs / "nova-hen-ps5.elf", "ab") as f:
            f.write(b"x")
        self.refused("nova-hen-ps5.elf does not match its .sha256")

    def test_checksum_of_the_other_console(self):
        shutil.copy(self.elfs / "nova-hen-ps5.elf.sha256", self.elfs / "nova-hen-ps4.elf.sha256")
        self.refused("nova-hen-ps4.elf does not match its .sha256")

    def test_not_an_elf(self):
        self.write_elf("ps4", b"<html>")
        self.refused("nova-hen-ps4.elf is not an ELF file")

    def test_missing_files(self):
        for name in ("nova-hen-ps5.elf.sha256", "nova-hen-ps5.elf"):
            (self.elfs / name).unlink()
            self.refused("lacks nova-hen-ps5.elf")


class SdkPin(unittest.TestCase):
    def test_workflows_use_the_pinned_commit(self):
        pin = re.search(r'^set\(NOVA_SDK_COMMIT "([0-9a-f]{40})"', (REPO / "CMakeLists.txt").read_text(), re.M)[1]
        for name in ("ci.yml", "release.yml"):
            text = (REPO / ".github/workflows" / name).read_text()
            self.assertEqual(re.findall(r"^\s*NOVA_SDK_REF:\s*(\S+)", text, re.M), [pin], name)


if __name__ == "__main__":
    unittest.main()
