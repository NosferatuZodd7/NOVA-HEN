# Baseline builds

What was built, with what, and what that proves. Verification levels as in
`docs/ECOSYSTEM.md`: host builds reach **Automated tests passed**; console
builds reach **Build verified** only. The published test versions
(`v0.1.0-dev.1`, `v0.1.0-dev.2` and later, [releases](releases/README.md)) are
console builds made by `release.yml`; `v0.1.0-dev.2` was seen to work in part on
one PS4 ([HARDWARE_TEST_PLAN.md](HARDWARE_TEST_PLAN.md#10-runs-so-far)).
Nothing has run on a PS5.

## Host (Linux)

Tools: Ubuntu 24.04, GCC 13.3.0, Clang 18.1.3, CMake 3.28.3, Ninja 1.11.1,
NOVA-SDK at the pinned commit (`NOVA_SDK_COMMIT` in `CMakeLists.txt`).

The default `../nova-sdk` checkout is used as it is; CMake warns when it is at
another commit or has local changes. The results below come from a separate,
clean checkout of the pinned commit (`-DNOVA_SDK_DIR=...`): a build once picked
up a half-written sibling checkout that another session was changing.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DNOVA_HEN_WERROR=ON
cmake --build build -j2 && ctest --test-dir build --output-on-failure

CC=clang CXX=clang++ cmake -S . -B build-clang -G Ninja -DCMAKE_BUILD_TYPE=Debug -DNOVA_HEN_WERROR=ON
cmake --build build-clang -j2 && ctest --test-dir build-clang --output-on-failure

cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  "-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer"
cmake -S . -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug "-DCMAKE_CXX_FLAGS=-fsanitize=thread"
```

| Build | Result |
|---|---|
| GCC 13.3, `-Werror` | 9/9 tests passed |
| Clang 18.1, `-Werror` | 9/9 passed |
| GCC, ASan + UBSan | 9/9 passed |
| GCC, TSan | 9/9 passed |

The tests are the executables `test_common`, `test_jobs`, `test_profiles`,
`test_services`, `test_bridge`, `test_security`, `test_transport` and
`test_integration_sdk`, and `watch_tool`. `test_integration_sdk` runs the real
NOVA-SDK client against the Bridge over loopback TCP; it exits 77 (skipped)
when the SDK client target is absent. `watch_tool` (`tests/test_watch_tool.py`,
Python 3) runs `nova-watch` against `nova-bridge-host`; it is not registered
without the SDK client or Python 3. Clang sanitizer builds were not run here because the container has no
`libclang_rt` sanitizer runtimes; CI runs ASan+UBSan and TSan with the
runner's default compiler.

NOVA-SDK's black-box conformance tool, against the simulated host Bridge
(NOVA-SDK v1 freeze candidate 2 plus draft 1.2, `4480563`, the commit
`NOVA_SDK_COMMIT` in `CMakeLists.txt` pinned then; now `07c9f52`):

```sh
python3 ../nova-sdk/conformance/run_with_bridge.py --conformance /path/to/nova-conformance \
  -- --limits --revoke-self -- build/nova-bridge-host --port 0
```

No `--approve-elevated`: like the consoles, the host Bridge then grants no
privileged scope, and `--revoke-self` needs none. Result: 77 passed, 0 failed,
4 skipped (without `--limits`: 69 passed, 3 skipped). Skipped:
`capabilities.unsupported_rejected` and `capabilities.unavailable_rejected`
(the default fixture has no protocol capability in those states; `test_bridge`
covers both with its own fixtures), `limits.in_flight` (not observable
black-box) and `session.expiry` (it runs only with a session lifetime of at
most 15 s; the Runtime's is 1 h). Add `--session-ttl-ms 5000` (a host-only test
flag, not in the console builds) after `--port 0` to run it too. Result then: 78 passed, 0 failed, 3 skipped
(without `--limits`: 70 passed, 2 skipped).

### Draft 1.2 working tree (files metadata, klog relay; not released)

Built from the draft 1.2 working tree before it was committed (NOVA-SDK draft 1.2,
pinned as `4480563` at the time). Not a release baseline.

| Build | Result |
|---|---|
| GCC 13.3, `-DNOVA_HEN_WERROR=ON` | 10/10 tests passed (new: `files_klog`, 9 cases) |
| Clang 18.1, `-DNOVA_HEN_WERROR=ON` | 10/10 passed |
| GCC, ASan + UBSan | 10/10 passed |
| GCC, TSan | 10/10 passed (`test_files_klog` also 10 runs in a row) |

Conformance (`--limits --revoke-self`, `nova-bridge-host --port 0`):

| Host Bridge options | Result |
|---|---|
| built-in fixture (files and klog unsupported) | 79 passed, 0 failed, 6 skipped |
| `--fixtures fixtures/host/default.json` | 89 passed, 0 failed, 5 skipped (`klog.read`: scope not granted) |
| same, `--approve-elevated` (klog port 0: service absent) | 90 passed, 0 failed, 4 skipped |
| same, `--approve-elevated --klog-port N` with a test service on 127.0.0.1 | 92 passed, 0 failed, 4 skipped |

Console ELFs from this tree (commands below): both link with `-Werror`; the new
code imports `lstat`, `realpath`, `open`, `opendir`, `readdir`, `closedir`,
`fstat`, `connect`, `poll`, `recv`, all declared in the SDKs' public headers
(`dirfd` is a macro in the PS4 headers and a declared function in the PS5
ones). Build verified only; **needs hardware test**.

### Draft 1.2 console notices and on-screen approval (NOVA-SDK `ffa5109`)

Conformance (`--limits --revoke-self`, `nova-bridge-host --port 0`), NOVA-SDK `ffa5109`:

| Host Bridge options | Result |
|---|---|
| built-in fixture (draft 1.2 features off) | 81 passed, 0 failed, 8 skipped |
| `--fixtures fixtures/host/default.json` | 91 passed, 0 failed, 7 skipped |
| same, `--notify --screen-approval` | 97 passed, 0 failed, 4 skipped (`approval.*` and `notify.*` all pass) |

The skips without the features include `notify.granted` (capability
unsupported) and `approval.screen_grants` (no code on the screen). Host tests:
10/10 with GCC; console payloads build in CI. Build verified only.

### Draft 1.2 files gate and free space (NOVA-SDK `72b090d`)

Conformance (`--limits --revoke-self`, `nova-bridge-host --port 0`), NOVA-SDK
`72b090d` (its `files.roots` check now validates `free_bytes`):

| Host Bridge options | Result |
|---|---|
| built-in fixture | 81 passed, 0 failed, 8 skipped |
| `--fixtures fixtures/host/default.json` | 91 passed, 0 failed, 7 skipped |
| same, `--notify --screen-approval` | 97 passed, 0 failed, 4 skipped |

Host tests: 10/10 with GCC, Clang, ASan+UBSan and TSan. On PS4/PS5 the files
backend is off unless `features.files` is true. Build verified only.

### Draft 1.2 discovery probe (NOVA-SDK `1638dfa`)

Conformance (`--limits --revoke-self`, `nova-bridge-host --port 0`), NOVA-SDK
`1638dfa` (discovery checks; redaction by a linear scanner):

| Host Bridge options | Result |
|---|---|
| built-in fixture | 82 passed, 0 failed, 9 skipped (`discovery.check_order` passes as unsupported) |
| `--fixtures fixtures/host/default.json` | 95 passed, 0 failed, 7 skipped (`discovery.*` all pass; 11 of 14 keys with a value) |
| same, `--notify --screen-approval` | 101 passed, 0 failed, 4 skipped |

Host tests: 10/10 with GCC, Clang, ASan+UBSan and TSan. No `std::regex` left
in the runtime. On PS4/PS5 the probe is off unless `features.discovery` is
true. Build verified only.

### Draft 1.2 free disk space (NOVA-SDK `bcdbf4b`)

Conformance (`--limits --revoke-self`, `nova-bridge-host --port 0`), NOVA-SDK
`bcdbf4b` (free disk space checks):

| Host Bridge options | Result |
|---|---|
| built-in fixture | 84 passed, 0 failed, 9 skipped (`space.unsupported` passes: off by default) |
| `--fixtures fixtures/host/default.json` | 97 passed, 0 failed, 7 skipped |
| same, `--notify --screen-approval --disk-space` | 104 passed, 0 failed, 4 skipped (`space.*` all pass) |

Old against new, without `--limits --revoke-self`: the conformance tool of
NOVA-SDK `843ce4f` against this Bridge passes with the feature off and on; a
client of `bcdbf4b` against a Bridge pinned to `843ce4f` does not find
`storage.space` in the manifest, gets `METHOD_NOT_FOUND` when it asks anyway,
and stays connected.

Host tests: 12/12 with GCC. On PS4/PS5 the feature is off unless
`features.disk_space` is true. Build verified only.

### Draft 1.2 free disk space and stricter console notices together (NOVA-SDK `574ff14`)

Conformance (`--limits --revoke-self`, `nova-bridge-host --port 0`), NOVA-SDK
`574ff14`:

| Host Bridge options | Result |
|---|---|
| built-in fixture | 84 passed, 0 failed, 9 skipped (both off by default) |
| `--fixtures fixtures/host/default.json` | 97 passed, 0 failed, 7 skipped |
| same, `--disk-space` | 98 passed, 0 failed, 7 skipped |
| same, `--notify` | 102 passed, 0 failed, 6 skipped |
| same, `--notify --disk-space` | 103 passed, 0 failed, 6 skipped |
| same, `--notify --screen-approval --disk-space` | 105 passed, 0 failed, 4 skipped |

Host tests: 12/12 with GCC. Both console payloads build with `-Werror`. Build
verified only.

### Draft 1.2 Remote Play registration (working tree; NOVA-SDK draft §10.8, after `07c9f52`)

Built from the working trees before they were committed. Conformance (`--limits
--revoke-self`, `nova-bridge-host --port 0`):

| Host Bridge options | Result |
|---|---|
| built-in fixture | 86 passed, 0 failed, 11 skipped (off by default) |
| `--fixtures fixtures/host/default.json` | 99 passed, 0 failed, 9 skipped |
| same, `--remote-play` | 99 passed, 0 failed, 8 skipped (`remoteplay.users`: scope not granted) |
| same, `--notify --screen-approval --disk-space --remote-play` | 114 passed, 0 failed, 4 skipped (`remoteplay.*` all pass) |

Host tests: 15/15 with GCC. Both console payloads build with `-Werror`, need the
same three libraries as before and import the same symbols: the functions of
`remoteplay.*` are opened at run time. Build verified only.

## Console payloads (cross-build only)

The NOVA Runtime builds as an ordinary payload ELF for a console already in
homebrew state, by any activator. The payload SDKs are the public binary releases:

| SDK | Release | sha256 of the zip |
|---|---|---|
| [ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk) | v0.9, `ps4-payload-sdk.zip` | `3190e88255a72161e5ce2f22a8ae8f638a2c5a9d1ff1e0209ed692d36b4d9ec5` |
| [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) | v0.50, `ps5-payload-sdk.zip` | `2993a69e52fea04a32bf1753318fc60b3f918ab635bdf946870e7d1849557bb2` |

Both SDKs drive the host LLVM found through `llvm-config` (15 to 21; here
LLVM 18.1.3 with `clang` and `ld.lld`). Set `LLVM_CONFIG` to an absolute path
to pick one: the SDK resolves a relative name against the current directory.

```sh
export LLVM_CONFIG=/usr/bin/llvm-config-18     # optional
cmake -S . -B build-ps4 -G Ninja -DCMAKE_BUILD_TYPE=Release -DNOVA_HEN_WERROR=ON \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchains/ps4.cmake -DPS4_PAYLOAD_SDK=/path/to/ps4-payload-sdk
cmake --build build-ps4 -j2                    # build-ps4/source/platform/ps4/nova-hen-ps4.elf

cmake -S . -B build-ps5 -G Ninja -DCMAKE_BUILD_TYPE=Release -DNOVA_HEN_WERROR=ON \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchains/ps5.cmake -DPS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
cmake --build build-ps5 -j2                    # build-ps5/source/platform/ps5/nova-hen-ps5.elf
```

For firmware 14.23 to 14.42 the PS5 SDK needs the start-up code of its commit `dfcd88c` over the v0.50 release, as CI does:
`make -C sdk/crt install DESTDIR=/path/to/ps5-payload-sdk`, with `LLVM_CONFIG` set.

`PS4_PAYLOAD_SDK` / `PS5_PAYLOAD_SDK` may also come from the environment. The
toolchain files turn tests off; there is nothing to run on the build host.

| Output | Result | Size | Imports |
|---|---|---|---|
| `nova-hen-ps4.elf` | compiles and links with `-Werror`, x86-64 PIE | about 2.4 MB | `libkernel_web.sprx`, `libSceLibcInternal.sprx`, `libSceNet.sprx` (libc, pthread and socket symbols only) |
| `nova-hen-ps5.elf` | compiles and links with `-Werror`, x86-64 PIE | about 2.4 MB | same three libraries |

Level: **Build verified**. The builds of this section were not run on any console; for the published test versions see
the top of this page.

### Problems met and how they were handled

- The SDK's `orbis-ld` wrapper (ps4-payload-sdk v0.9) builds its linker-script
  path from the `PS4_PAYLOAD_SDK` environment variable; without it the link
  fails with `cannot find linker script /ldscripts/elf_x86_64.x`.
  `cmake/toolchains/ps4.cmake` passes the script with `-Wl,-T,...`, so the
  build does not depend on the environment.
- CMake's compiler checks re-read the toolchain file without the cache; the
  toolchain files export the SDK path to the environment for those checks.
- The SDKs' static libc++ has `std::filesystem`, but the payload libc does not
  export `openat`, `unlinkat`, `fchmodat` and `pathconf`, so any use of it fails
  to link. The NOVA Runtime uses small POSIX helpers instead (`common/fs`), on every
  platform.
- The PS4 payload libc does not export `__xuname`, which `uname()` needs. The PS4
  backend reads `kern.ostype` / `kern.osrelease` with `sysctl`. The PS5 backend
  uses `uname()`, which links there.
- Randomness: NOVA-SDK reads `/dev/urandom` on these targets (`__unix__`, not
  Linux). Whether a payload may open it on a console is **not verified**. The
  Bridge probes it at start and fails closed (pairing and login refused, see
  `docs/SECURITY_THREAT_MODEL.md`); there is no weak fallback.

### What was not used

- The unified [ps-payload-dev/sdk](https://github.com/ps-payload-dev/sdk)
  source build (`make all && make all install`) was not run: this build
  environment's permission policy refused the command. That SDK documents
  Clang 21 or newer for its libc++ step; this host has Clang 18. It publishes no
  binary release. The per-console releases above were used instead.
- The OpenOrbis PS4 toolchain (v0.5.4) was downloaded only to compare headers.
  The NOVA Runtime does not build with it.
- The SDKs ship stub libraries for more system modules than their headers
  declare. The NOVA Runtime calls only functions declared in the SDKs' public headers
  (FreeBSD libc, POSIX) and the named per-function exceptions, so anything that would need an undeclared function is
  reported as `Unsupported` (see `docs/COMPATIBILITY_MATRIX.md`). The SDKs'
  kernel memory helpers (`ps4/kernel.h`, `ps5/kernel.h`) are never used by NOVA's code (the PS5 SDK's own start
  code and its `dlopen` use them).

## CI

`.github/workflows/ci.yml` runs the host builds (GCC and Clang with `-Werror`,
ASan+UBSan, TSan), the conformance run above (GCC job) and a `console` job that downloads the two pinned SDK
releases, checks their sha256, installs LLVM 18 (`clang-18`, `lld-18`,
`llvm-18`) and cross-builds both payloads. The console job's steps were run
locally with the same zips and LLVM 18; its first run on GitHub's runners is
still to be observed.
