#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/release/ with made-up ELF files, in a temporary copy of the repository's release inputs and a made-up NOVA-SDK
checkout: the manifest of a good run matches the files, and bad inputs are refused; with a made-up `gh`, only what the
owner allows is published, whole, and tagged at the commit that was built. Also: only a build of release.yml announces a
release, the workflows name the NOVA-SDK commit CMakeLists.txt pins, and release.yml is only started by hand.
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


def mark(release):
    """What an ELF that announces `release` holds (source/bridge/server/bridge.cpp)."""
    return b"\x01bridge_release=" + release.encode() + b"\0"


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
        self.data = {"ps4": b"\x7fELF" + b"4" * 100 + mark(TAG[1:]), "ps5": b"\x7fELF" + b"5" * 250 + mark(TAG[1:])}
        for c, data in self.data.items():
            self.write_elf(c, data)

    def write_elf(self, c, data):
        name = f"nova-hen-{c}.elf"
        (self.elfs / name).write_bytes(data)
        (self.elfs / f"{name}.sha256").write_text(f"{hashlib.sha256(data).hexdigest()}  {name}\n")

    def run_script(self, tag=TAG, **env):
        env = {"PATH": os.environ["PATH"], "GITHUB_SHA": self.commit, **env}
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

    def test_tags(self):
        for tag in (f"v{VERSION}", f"v{VERSION}-test.1", f"v{VERSION}-dev.0", f"v{VERSION}-dev.1x", f"{VERSION}-dev.1",
                    f"v{VERSION}-dev.1234567890",
                    "v99.0.0-dev.1"):
            with self.subTest(tag):
                self.refused("is not v", tag=tag)
        for c in self.data:
            self.write_elf(c, b"\x7fELF" + mark(f"{VERSION}-local"))
        self.assertEqual(self.run_script(f"v{VERSION}-dry-run").returncode, 0)

    def test_elf_announces_another_release(self):
        good = self.data["ps5"]
        for bad in (b"", mark(TAG[1:] + "2"), mark(f"{VERSION}-dev.2"), mark(VERSION), mark(f"{VERSION}-local"),
                    mark(TAG), mark(TAG[1:]) + mark(f"{VERSION}-dev.2"), TAG[1:].encode() + b"\0"):
            with self.subTest(bad):
                self.write_elf("ps5", b"\x7fELF" + bad)
                self.refused(f"nova-hen-ps5.elf does not announce {TAG[1:]} ")
        self.write_elf("ps5", good)
        self.refused(f"does not announce {VERSION}-local ", tag=f"v{VERSION}-dry-run")
        self.refused(f"does not announce {TAG[1:]}2 ", tag=f"{TAG}2")
        self.assertEqual(self.run_script().returncode, 0)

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


    # check-request.sh and publish.sh, with a `gh` that answers from `state` and writes down what it is asked to create:
    # the tag comes with the release, on the target. An answer that is None is a call that fails.
    GH = """#!/usr/bin/env python3
import json, os, subprocess, sys
state = json.load(open(os.environ["STATE"]))
a = sys.argv[1:]
def answer(key, value):
    if state[key] is None:
        sys.exit(1)
    print(value())
def jq(data):
    return subprocess.run(["jq", a[a.index("--jq") + 1]], input=json.dumps(data), check=True, capture_output=True,
                          text=True).stdout.strip().strip('"')
if a[:2] == ["api", "repos/o/r/environments/release"]:
    answer("rules", lambda: jq({"protection_rules": [{"type": t} for t in state["rules"]]}))
elif a[0] == "api" and a[1].startswith("repos/o/r/git/matching-refs/tags/"):
    asked = "refs/tags/" + a[1].split("/tags/", 1)[1]
    answer("tags", lambda: jq([{"ref": r} for r in ["refs/tags/" + t for t in state["tags"]] if r.startswith(asked)]))
elif a[:2] == ["api", "repos/o/r/releases?per_page=100"]:
    answer("releases", lambda: jq([{"tag_name": t} for t in state["releases"]]))
elif a[0] == "api" and a[1].startswith("repos/o/r/git/ref/tags/"):
    answer("lands", lambda: jq({"object": {"sha": state["tags"][a[1].rsplit("/", 1)[1]]}}))
elif a[:2] == ["release", "create"]:
    state["created"].append(a[2:])
    state["tags"][a[2]] = state["lands"] or a[a.index("--target") + 1]
else:
    sys.exit("not expected: %s" % a)
json.dump(state, open(os.environ["STATE"], "w"))
"""

    def workflow_step(self, script, *args, state=None, **env):
        bin_dir, state_file = self.tmp / "bin", self.tmp / "state.json"
        bin_dir.mkdir(exist_ok=True)
        (bin_dir / "gh").write_text(self.GH)
        (bin_dir / "gh").chmod(0o755)
        state_file.write_text(json.dumps({"rules": ["branch_policy", "required_reviewers"], "tags": {}, "releases": [],
                                          "lands": "", "created": [], **(state or {})}))
        output = self.tmp / "output"
        output.write_text("")
        env = {"PATH": f"{bin_dir}:{os.environ['PATH']}", "STATE": str(state_file), "GITHUB_OUTPUT": str(output),
               "GITHUB_REPOSITORY": "o/r", "GITHUB_REF": "refs/heads/main", "GITHUB_SHA": self.commit,
               "DEFAULT_BRANCH": "main", "NOVA_PUBLISH_RELEASES": "true", "REQUESTED": TAG, **env}
        r = subprocess.run(["bash", str(self.root / "tools/release" / script), *map(str, args)], env=env,
                           capture_output=True, text=True)
        return r, output.read_text(), json.loads(state_file.read_text())["created"]

    # What stops a request, before the build and after the approval alike.
    REFUSALS = [
        ("is not v", {"REQUESTED": f"v{VERSION}"}), ("is not v", {"REQUESTED": f"v{VERSION}-dev.0"}),
        ("is not v", {"REQUESTED": f"v{VERSION}-dry-run"}), ("is not v", {"REQUESTED": "v99.0.0-dev.1"}), ("is not v", {"REQUESTED": f"v{VERSION}-dev.1234567890"}),
        ("is not v", {"REQUESTED": f"{TAG}\npublish=true"}), ("is not v", {"REQUESTED": " "}),
        ("Only the default branch", {"GITHUB_REF": "refs/heads/other"}),
        ("Only the default branch", {"GITHUB_REF": "refs/tags/main"}),
        ("NOVA_PUBLISH_RELEASES is not true", {"NOVA_PUBLISH_RELEASES": ""}),
        ("NOVA_PUBLISH_RELEASES is not true", {"NOVA_PUBLISH_RELEASES": "false"}),
        ("has no required reviewer", {"state": {"rules": []}}),
        ("has no required reviewer", {"state": {"rules": ["wait_timer", "branch_policy"]}}),
        ("'release' does not exist or cannot be read", {"state": {"rules": None}}),
        (f"The tag {TAG} already exists", {"state": {"tags": {TAG: "0" * 40, f"{TAG}0": "0" * 40}}}),
        ("tags could not be read", {"state": {"tags": None}}),
        (f"A release {TAG} already exists", {"state": {"releases": [f"{TAG}0", TAG]}}),
        ("releases could not be read", {"state": {"releases": None}}),
    ]

    def test_request(self):
        # dev.10 is not dev.1
        r, output, _ = self.workflow_step("check-request.sh", state={"tags": {f"{TAG}0": "0" * 40},
                                                                     "releases": [f"{TAG}0"]})
        self.assertEqual((r.returncode, output), (0, f"publish=true\ntag={TAG}\n"), r.stdout)
        # No version: a dry run, wherever it runs and whatever the variable says.
        for env in ({}, {"GITHUB_REF": "refs/heads/other"}, {"NOVA_PUBLISH_RELEASES": ""}):
            r, output, _ = self.workflow_step("check-request.sh", REQUESTED="", **env)
            self.assertEqual((r.returncode, output), (0, f"publish=false\ntag=v{VERSION}-dry-run\n"), r.stdout)
        for message, env in self.REFUSALS:
            with self.subTest(message, **env):
                r, output, _ = self.workflow_step("check-request.sh", **env)
                self.assertNotEqual(r.returncode, 0)
                self.assertIn(message, r.stdout)
                self.assertEqual(output, "")

    def test_publish(self):
        self.assertEqual(self.run_script().returncode, 0)
        r, _, created = self.workflow_step("publish.sh", self.out)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(len(created), 1)
        args = created[0]
        self.assertEqual((args[0], args[args.index("--target") + 1]), (TAG, self.commit))
        self.assertIn("--prerelease", args)
        # Every assembled file but the notes, which are its text.
        self.assertEqual(args[args.index("--notes-file") + 1], str(self.out / "notes.md"))
        self.assertEqual({a for a in args if a.startswith(str(self.out)) and not a.endswith("notes.md")},
                         {str(f) for f in self.out.iterdir() if f.name != "notes.md"})

        # A tag that did not land on the commit that was built is said.
        for message, lands in (("its tag is at 1111", "1" * 40), ("its tag could not be read", None)):
            r, _, _ = self.workflow_step("publish.sh", self.out, state={"lands": lands})
            self.assertNotEqual(r.returncode, 0)
            self.assertIn(message, r.stdout)

    def test_publish_refusals(self):
        self.assertEqual(self.run_script().returncode, 0)
        for message, env in [*self.REFUSALS, ("No version was asked for", {"REQUESTED": ""}),
                             ("are not those of", {"REQUESTED": f"v{VERSION}-dev.2"}),
                             ("are not those of", {"GITHUB_SHA": "0" * 40})]:
            with self.subTest(message, **env):
                r, _, created = self.workflow_step("publish.sh", self.out, **env)
                self.assertNotEqual(r.returncode, 0)
                self.assertIn(message, r.stdout)
                self.assertEqual(created, [])
        # A wrong size in the manifest, or a console's file missing from it: the apps would refuse that release.
        manifest = self.out / "nova-hen-manifest.json"
        good = manifest.read_text()
        for c in self.data:
            for change in (lambda f: f[c].update(size=f[c]["size"] + 1), lambda f: f.pop(c)):
                bad = json.loads(good)
                change(bad["files"])
                manifest.write_text(json.dumps(bad))
                r, _, created = self.workflow_step("publish.sh", self.out)
                self.assertNotEqual(r.returncode, 0)
                self.assertIn(f"The manifest gives nova-hen-{c}.elf another size", r.stdout)
                self.assertEqual(created, [])
        manifest.write_text(good)
        # An ELF changed after it was assembled, alone and with its .sha256.
        elf, data = self.out / "nova-hen-ps4.elf", self.data["ps4"] + b"x"
        elf.write_bytes(data)
        for checksum in (None, f"{hashlib.sha256(data).hexdigest()}  {elf.name}\n"):
            if checksum:
                (self.out / f"{elf.name}.sha256").write_text(checksum)
            r, _, created = self.workflow_step("publish.sh", self.out)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("An ELF is not the one", r.stdout)
            self.assertEqual(created, [])


class Announced(unittest.TestCase):
    RELEASE_YML = "NosferatuZodd7/NOVA-HEN/.github/workflows/release.yml@refs/heads/main"

    def configure(self, release, workflow):
        r = subprocess.run([os.environ.get("CMAKE_COMMAND", "cmake"), f"-DPROJECT_VERSION={VERSION}",
                            f"-DNOVA_HEN_RELEASE={release}", "-P", str(REPO / "cmake/release.cmake")],
                           env={"PATH": os.environ["PATH"], "GITHUB_WORKFLOW_REF": workflow}, capture_output=True, text=True)
        return r.returncode, re.findall(r"bridge_release: (\S+)", r.stdout), " ".join(r.stderr.split())

    def test_only_the_release_workflow_gives_a_number(self):
        others = ("", self.RELEASE_YML.replace("release.yml", "ci.yml"), self.RELEASE_YML.replace("NOVA-HEN", "fork"),
                  "x/" + self.RELEASE_YML, self.RELEASE_YML.replace("release.yml", "release.yml.yml"))
        for release in (VERSION, f"{VERSION}-dev.3", f"{VERSION}-dev.12"):
            self.assertEqual(self.configure(release, self.RELEASE_YML), (0, [release], ""))
            for workflow in others:
                with self.subTest(release, workflow=workflow):
                    code, announced, why = self.configure(release, workflow)
                    self.assertNotEqual(code, 0)
                    self.assertEqual(announced, [])
                    self.assertIn("only for .github/workflows/release.yml", why)
        # No number, a dry run of release.yml included: a build that says it is not a release.
        for workflow in (self.RELEASE_YML, *others):
            self.assertEqual(self.configure("", workflow), (0, [f"{VERSION}-local"], ""))

    def test_wrong_numbers(self):
        for release in (f"v{VERSION}-dev.3", f"{VERSION}-dev.0", f"{VERSION}-dev.03", f"{VERSION}-dev.", f"{VERSION}-dev.3x",
                        f"{VERSION}-dev.3\n", f"{VERSION}-local", f"{VERSION}-dry-run", "99.0.0-dev.1", f"1{VERSION}",
                        VERSION.replace(".", "x"), "0", "OFF", " ", f"{VERSION}-dev.1234567890"):
            with self.subTest(release):
                code, announced, why = self.configure(release, self.RELEASE_YML)
                self.assertNotEqual(code, 0)
                self.assertEqual(announced, [])
                self.assertIn("it must be", why)

    @unittest.skipUnless("NOVA_BRIDGE_HOST" in os.environ, "run by ctest")
    def test_the_build_holds_it_once_and_whole(self):
        found = re.findall(rb"bridge_release=([^\0]*)\0", Path(os.environ["NOVA_BRIDGE_HOST"]).read_bytes())
        self.assertEqual(set(found), {os.environ["NOVA_HEN_ANNOUNCED"].encode()})

    def test_the_number_goes_from_the_request_to_the_console_builds(self):
        release, ci = ((REPO / ".github/workflows" / f"{name}.yml").read_text() for name in ("release", "ci"))
        self.assertIn("    with: # what the ELFs announce; none in a dry run\n      release: ${{ needs.request.outputs.publish"
                      " == 'true' && needs.request.outputs.tag || '' }}\n", release)
        # Through the environment, never pasted into a command, and only for the console ELFs.
        self.assertEqual(re.findall(r".*inputs\.release.*", ci), ["          RELEASE: ${{ inputs.release }}"])
        self.assertEqual(re.findall(r".*(?:\$RELEASE|\{RELEASE|NOVA_HEN_RELEASE).*", ci),
                         ['          "-DNOVA_HEN_RELEASE=${RELEASE#v}"'])
        self.assertIn("NOVA_HEN_RELEASE", ci[ci.index("\n  console:"):ci.index("\n  nova-watch-windows:")])


class Workflow(unittest.TestCase):
    def test_only_by_hand_and_only_after_the_approval(self):
        text = (REPO / ".github/workflows/release.yml").read_text()
        self.assertRegex(text, r"(?m)^on:\n  workflow_dispatch:\n(    .*\n)+\nconcurrency:")
        jobs = dict(re.findall(r"(?m)^  (\w+):\n((?:(?:    .*)?\n)+)", text[text.index("\njobs:"):]))
        # Only the job that waits for the owner may write, and only it runs publish.sh.
        for name, job in jobs.items():
            waits = "\n    environment: release\n" in job
            self.assertEqual(waits, name == "publish", name)
            self.assertEqual("contents: write" in job, waits, name)
            self.assertEqual("publish.sh" in job, waits, name)
        # GitHub's own words, asked for before the build and again by the job that publishes.
        self.assertIn("\n    if: needs.request.outputs.publish == 'true'\n", jobs["publish"])
        asked = """        env:
          GH_TOKEN: ${{ github.token }}
          REQUESTED: ${{ inputs.version }}
          DEFAULT_BRANCH: ${{ github.event.repository.default_branch }}
          NOVA_PUBLISH_RELEASES: ${{ vars.NOVA_PUBLISH_RELEASES }}
        run: bash """
        self.assertIn(asked + "tools/release/check-request.sh\n", jobs["request"])
        self.assertIn(asked + "NOVA-HEN/tools/release/publish.sh dist\n", jobs["publish"])
        self.assertNotIn("continue-on-error", text)
        # A red CI stops the rest.
        self.assertIn("\n    needs: [request, ci]\n", jobs["assemble"])
        self.assertIn("\n    needs: [request, assemble]\n", jobs["publish"])
        self.assertEqual([name for name in jobs if "actions: read" in jobs[name]], ["request", "publish"])
        self.assertRegex(text, r"(?m)^permissions:\n  contents: read\n")


class SdkPin(unittest.TestCase):
    def test_workflows_use_the_pinned_commit(self):
        pin = re.search(r'^set\(NOVA_SDK_COMMIT "([0-9a-f]{40})"', (REPO / "CMakeLists.txt").read_text(), re.M)[1]
        for name in ("ci.yml", "release.yml"):
            text = (REPO / ".github/workflows" / name).read_text()
            self.assertEqual(re.findall(r"^\s*NOVA_SDK_REF:\s*(\S+)", text, re.M), [pin], name)


if __name__ == "__main__":
    unittest.main()
