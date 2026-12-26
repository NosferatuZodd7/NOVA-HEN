# Changelog

All notable changes to the NOVA Runtime (repository `NOVA-HEN`). Versions follow SemVer independently of the
protocol version.

## Unreleased

- PS5: the payload is built to start on firmware 14.23, 14.40 and 14.42 too. Until now it stopped there without a message, because
  the start-up code of ps5-payload-sdk v0.50 knows firmware up to 14.22; it now comes from a later commit of that SDK, and
  CI checks that the built file lists 14.42. **Build verified only**: not tried on a console.
- Draft 1.2 `remoteplay.users` and `remoteplay.register` (NOVA-SDK PROTOCOL.md §10.8): an app can read who is signed in
  on the console, with the account id Remote Play needs, and get the PIN of a registration, so that nobody types either.
  New privileged scope `PAIR_REMOTE_PLAY`; **off** unless `features.remote_play` is true. One PIN on the console at a
  time, 120 s at most, always after a notice with the app's name, and invalidated when it is not used, when its session,
  device or connection ends and when NOVA stops. The PIN and the account ids are in no log, event, report or notice.
  Console calls run off the connections' threads, one at a time, with 3 s to answer. PS4: the users only (its SDK has no
  Remote Play library). On a console it also needs `features.screen_approval`, the only way to get the scope. The system
  functions are named exceptions, with their evidence, in COMPATIBILITY_MATRIX.md: two sources disagree on whether
  `sceRemoteplayInitialize` returns when a payload calls it. Host: `nova-bridge-host --remote-play`, a `remote_play`
  section in the fixture, the test program `remote_play`, conformance in CI. HARDWARE_TEST_PLAN.md A21. **Build verified
  and host tests only**: never run on a console, needs a hardware test.
- New CI job with the two apps' own code: OrbisLink's `NovaLink` and OrbisLink TV's `NovaClient`, each at a commit of its
  repository, on one `nova-bridge-host` (`tests/apps/`). Both pair and work at the same time; the network of one goes and
  the other goes on; the PC app is closed and opens again; NOVA starts again and is replaced by another build, and nobody
  needs a code; the TV forgets itself and the PC goes on. Host only; the TV app keeps its credential in memory there.
- Transport: a message has a time limit to go out, 5 s in all and 0.5 s while NOVA stops; one that does not go whole ends
  its connection. **Host tests only**.
- Draft 1.2 `files.*`: a USB drive that stops answering no longer hangs anything (it held the connection that asked, the
  check for new drives, and with it the stop of NOVA). Every call on a drive now runs on that drive's own thread, one at
  most, by the mechanism of `storage.getSpace` (now `services/drive_reads.hpp`, shared by both): `files.list` and
  `files.stat` are answered within about 2 s (`CAPABILITY_UNAVAILABLE`), and another drive, `storage.getSpace`, another
  client and the stop of NOVA do not wait. The check goes ahead of the requests that wait, so a drive that is only busy
  stays available. The root becomes `available: false` when the check that runs every 5 s gets
  no answer either (up to about 7 s later) and until a check is answered; before that each request waits its own 2 s. A
  drive plugged in while another one is stuck is announced at once. A folder that cannot be read to its end (a drive
  pulled out meanwhile) is an error, no longer a list with part of the names. New test program `stuck_drive`: each call that can hang, two
  drives, a drive that comes back, stopping meanwhile. Still **off** by default and turned on nowhere:
  `features.files` waits for the maintainer's review, then for HARDWARE_TEST_PLAN.md A14. **Build verified and host
  tests only**.
- The health check of the data directory's free space has the same limit: about 2 s, then `degraded` (`free space
  unknown: the disk does not answer`), and the stop of NOVA does not wait for that reading. It still waits for a data
  disk that is stuck: NOVA reads and writes its own files there with no limit. **Host tests only**.
- NOVA-SDK pin moved from `616e184` to `07c9f52`: Remote Play registration (draft 1.2, PROTOCOL.md §10.8).
- NOVA-SDK pin moved from `b5e6fd1` to `616e184`: a cancelled job after a crash, a busy drive stays available (contract text),
  and the try at which `limits.connections` passed (conformance); the protocol code is the same.
- NOVA-SDK pin moved from `0872317` to `b5e6fd1`: what `jobs.cancel` answers and what `files.*` does when a drive
  does not answer (contract text and conformance; the protocol code is the same).
- New test program `two_apps`: two NOVA-SDK clients, a PC app and a TV app, on one `nova-bridge-host` at the same time.
  One leaves or is cut off and the other goes on; NOVA starts again or is replaced by another build and both come back
  without a code; forgetting one leaves the other; two pairings begun at the same moment. Host only.
- Fixed: a second NOVA on the same data folder. With the same address and port it already ended by itself, but with
  another port or address in `config.json` (for example after `lan_enabled` was changed without ending the first) both
  could run, and each overwrote the other's `devices.json`, so an app lost its pairing. The runtime now holds a lock on
  `.lock` in its data folder; a second copy prints `NOVA is already running with this data directory; end it first`
  and exits before it reads or writes anything. A NOVA from before this change holds no lock. HARDWARE_TEST_PLAN.md
  A10. **Build verified and host tests only**.
- A second app can pair with a NOVA that is already running (draft 1.2, NOVA-SDK PROTOCOL.md §10.7). Once the payload
  loader's connection is closed, `auth.pair.begin` no longer answers `CAPABILITY_UNAVAILABLE`: the code is shown on the
  console's screen only, with the app's name, and the answer has `code_shown_on: "screen"`. With the connection open
  nothing changes. Such a code approves no privileged scope; that still needs `features.screen_approval` and a client
  that asks. At most 3 codes on the screen per address and 6 per console in any 60 s (`RATE_LIMITED`), approvals by code
  included; the toast that repeats an output code counts too, and is left out over the limit. The answer now waits up to
  2 s for the console's call: if that fails, hangs, cannot start or outlasts the request's `deadline_ms`, the pairing is dropped and answered
  `CAPABILITY_UNAVAILABLE`, also for approvals by code. On PS4 and PS5 a loader connection that the PC has closed is
  looked for in the 200 ms after the code was written to it; the screen then gets a new code. Always on, no `config.json` switch:
  decision and risks in SECURITY_THREAT_MODEL.md, "Pairing on the screen". Host: `nova-bridge-host --output-closed`, a
  third conformance run in CI. `nova-watch --pair` says where to look. HARDWARE_TEST_PLAN.md A11 and A20.
  **Build verified and host tests only**: never run on a console.
- The full version is announced: `bridge_release`, new and optional, in the hello and in `system.getInfo` (NOVA-SDK
  PROTOCOL.md §4.3), such as `0.1.0-dev.3`; `<version>-local` for any build that is not made by `release.yml`. It only
  informs. `bridge_version` keeps its value, now taken from the project's version. New CMake variable
  `NOVA_HEN_RELEASE` (`cmake/release.cmake`), refused outside `release.yml`; `make-release.sh` refuses an ELF that does
  not announce exactly its tag's version. `v0.1.0-dev.1` and `v0.1.0-dev.2` do not send the field.
- NOVA-SDK pin moved from `9e601fe` to `0872317`: pairing on the screen while the output is closed, and its limit.
- NOVA-SDK pin moved from `574ff14` to `9e601fe`: `bridge_release`, and a total limit for each request of its client
  (the tests' side only).
- NOVA-SDK pin moved from `843ce4f` to `574ff14`: draft 1.2 `storage.getSpace` and the stricter `console.notify`, both
  below.
- Draft 1.2 `storage.getSpace` (NOVA-SDK PROTOCOL.md §10.6): free and total bytes of one disk, asked for by a name from
  a fixed list (`internal`, `external`, `usb0`..`usb7`); NOVA alone maps a name to its place, and a path is refused.
  **Off** unless `config.json` sets `"features": {"disk_space": true}`. Scope `READ_TELEMETRY`, a default, so a paired
  app needs no new pairing. The numbers come from one `statfs()` call and count only when its `f_mntonname` is exactly
  the disk's place; otherwise, or with no such folder (`ENOENT`), `external` and `usbN` are `available: false`, with no
  number. Any other failed call, impossible or overflowing numbers, and an `internal` that is not at its place are
  `CAPABILITY_UNAVAILABLE`. Each request is answered within about 2 s. At most one read per disk, on its own thread,
  and the answer is sent when it comes: a drive that does not answer delays neither another disk, nor another request
  of the connection, nor the shutdown. Host: fixture `disks`, `nova-bridge-host --disk-space`; CI's second conformance
  run has it on. New test program `disk_space`, and `sdk_client_disk_space` in `integration_sdk`. HARDWARE_TEST_PLAN.md
  A19. Seen on one PS4 with `v0.1.0-dev.2`: the free space of the internal disk, a USB drive and an absent disk (A19,
  partial). PS5: build verified only.
- Fixed on PS4 and PS5: the free space of NOVA's data directory and of the USB roots of `files.roots` multiplied the
  signed `f_bavail` as if it were unsigned, so a disk whose reserve is in use showed a huge number. All reads now share
  the calculation of `storage.getSpace`: 0 then, and no number where the system's numbers are impossible. Ordinary
  numbers are the same.
- Draft 1.2 `console.notify` stricter (NOVA-SDK PROTOCOL.md §10.3): at most 3 notices per device and 6 for the whole
  console in any 60 s (was 3 per device in 30 s), counted by the Bridge in a list of at most 6 entries that a
  reconnection, a revocation or a new pairing does not reset. A text that looks private (redaction v1 would change it,
  or it has six digits alone) is `INVALID_REQUEST`; neither the error nor the log repeats it. A client name that looks
  private in the same way, or has nothing displayable, is left out of the toast (`NOVA: <text>`); the notice is not
  refused for it, and the pairing toast is as before. The Bridge now waits at most 2 s for the console's call and
  answers `BACKEND_ERROR` when the call returns an error or does not return, instead of `{}`; the notice has its own
  toast slot on PS4 and PS5, so one that hangs no longer holds back the pairing toast. Still **off** unless
  `features.notify`. New tests `console_notify_refuses_private_text_and_never_repeats_it`,
  `console_notify_leaves_out_a_client_name_that_looks_private`,
  `console_notify_counts_per_device_and_for_the_whole_console`,
  `console_notify_call_that_fails_or_hangs_leaves_the_bridge_alive`,
  `a_stuck_notice_does_not_hold_back_the_pairing_toast`. HARDWARE_TEST_PLAN.md A16. **Build verified and host tests
  only**: never shown on a console.
- Test builds for the apps to download: `tools/release/make-release.sh` also writes `nova-hen-manifest.json` (tag,
  version, this repository's commit, the NOVA-SDK commit and its protocol version, and each ELF's name, size and
  SHA-256), and `release.yml` publishes it with the other files. Release tags are now only `v<version>-dev.<N>`,
  always pre-releases; any other tag is refused, and so are a `GITHUB_SHA` that is not the checkout's commit and a
  `.sha256` that names another file. `release.yml` uses the pinned NOVA-SDK commit again (it still named `4480563`).
  New test `release_files` (`tests/test_release.py`): the script with made-up ELF files, and `NOVA_SDK_REF` in both
  workflows equal to `NOVA_SDK_COMMIT`. How a release is made and stopped: docs/releases/README.md. First
  one: `v0.1.0-dev.1` (2026-12-23). **Built and tested on the host only.**
- `release.yml` is started by hand, with the version to publish (empty: a dry run), and no longer by a pushed tag:
  only from the default branch, with `NOVA_PUBLISH_RELEASES` and the approval of the `release` Environment as before.
  GitHub makes the tag with the release, after the approval, on the commit that was built; a tag or a release that
  exists is refused. All of it is asked before the build (`tools/release/check-request.sh`) and again by the job that
  publishes (`tools/release/publish.sh`), so running that job again alone does not skip the reviewer.
- `tools/release/publish.sh` also checks each ELF's size against the manifest before it publishes: an app refuses a
  release where they differ.
- NOVA Bridge self-heal: a listening socket that fails is opened again on the same address and port with
  backoff (250 ms, doubling up to 8 s) instead of the accept loop spinning on it for ever; `system.getHealth` has
  a `listener` check, `degraded` with the reason meanwhile. Transient `accept()` errors (one aborted
  connection) keep the socket; running out of descriptors waits 200 ms instead of spinning. New test
  `listener_reopens_after_a_failure_and_reports_degraded_meanwhile` (shutdown() on the socket, two failed
  reopens). Not behind a flag: conformance only sees one more `ok` health check. **Build verified and host
  tests only**; still needs the rest-mode hardware run (HARDWARE_TEST_PLAN.md A8).
- Draft 1.2 klog relay aligned with NOVA-SDK PROTOCOL.md §10.2 (pin moved from `1638dfa` to `843ce4f`): each line
  is made valid UTF-8, cut to 4096 bytes and redacted (v1, `nova::protocol::redact_log_line`) before it enters the
  ring, so no unredacted line is ever held; `klog.read` says `redaction: "v1"`. Limits unchanged: 2000 lines,
  pages under 256 KiB, a reconnect attempt every 5 s. `READ_KERNEL_LOG` stays privileged. HARDWARE_TEST_PLAN.md
  A15 extended. **Build verified and host tests only.**
- No `std::regex` left in the runtime: the log redaction (`redact()`, run on text that holds client-chosen
  names) and the update manifest's version check are plain scanners with the same results (checked locally
  against the old expressions on 300 000 random inputs each). A backtracking engine is a time and stack risk on
  a console, and MSVC's gives up on long inputs.
- Draft 1.2 `discovery.probe` (NOVA-SDK PROTOCOL.md §10.5; pin moved from `72b090d` to `1638dfa`, which adds
  it and redacts with a linear scanner instead of `std::regex`): scope `READ_DISCOVERY` (opt-in), every key of the fixed list once, in order, each string redacted (v1) in
  the Bridge before the reply leaves; at most one probe per device in 10 s; the log gets key statuses only. On
  PS4/PS5 it is **off** unless `config.json` sets `"features": {"discovery": true}`; then the nine sysctl values
  are read by MIB (never written) and firmware, temperatures and the running title are `missing` (no provider in
  these builds). Host: fixture `discovery` (simulated values that need redaction), firmware, telemetry and
  game from the fixture. New tests `discovery_probe_redacts_before_anything_leaves` and
  `files_and_discovery_stay_off_on_a_console_unless_the_config_turns_them_on`. HARDWARE_TEST_PLAN.md A18.
  **Build verified and host tests only**: never run on a console.
- Draft 1.2 files on a console are now **off** unless `config.json` sets `"features": {"files": true}`; with it
  off the manifest says `files.read` is unsupported and why (the simulated host follows its fixture). `files.roots`
  adds `free_bytes` for an available root (statfs on PS4/PS5, the fixture's value on the host), and
  `files.roots_changed` is also published when that value appears, disappears or moves by 64 MiB since the last
  event (NOVA-SDK PROTOCOL.md §10.1; pin moved from `ffa5109` to `72b090d`, whose conformance checks
  `free_bytes`). New tests `files_free_space_moves_of_64_mib_are_announced`,
  `files_stay_off_on_a_console_unless_the_config_turns_them_on`. HARDWARE_TEST_PLAN.md A14 now turns the feature
  on first. **Build verified and host tests only**: USB roots never listed on a console.
- Draft 1.2 console notices and approval by on-screen code (NOVA-SDK PROTOCOL.md §10.3, §10.4; pin moved from
  `127d6fb` to `ffa5109`, which adds them). Both are **off** unless `config.json` turns them on in the new
  `features` section (`notify`, `screen_approval`; profiles cannot set it), and the start-up log warns when one
  is on. `console.notify {text}` (scope `NOTIFY_CONSOLE`, opt-in) shows `NOVA (<client>): <text>`, display-safe,
  1..120 code points, at most 3 per device in 30 s and one toast at a time (`RATE_LIMITED`); the text is never
  logged. With `screen_approval`, a pairing that requests a privileged scope shows its code only as a toast (never
  on stdout), says `code_shown_on: "screen"`, and entering it grants the privileged scopes requested; without a
  screen the pairing is refused (`CAPABILITY_UNAVAILABLE`). PS4/PS5 use the existing pairing-toast call and its
  single slot. Host: `nova-bridge-host --notify --screen-approval` (screen lines printed as `SIMULATED SCREEN`).
  New tests `console_notify_is_off_by_default`, `console_notify_shows_clean_prefixed_text_and_is_rate_limited`,
  `screen_approval_grants_privileged_scopes_only_through_the_screen`; CI runs conformance a second time with both
  features on. HARDWARE_TEST_PLAN.md A16, A17. **Build verified and host tests only**: never shown on a console.
- `nova-conformance.exe` for the hardware test on Windows (no WSL): the `nova-watch-windows` CI job also builds
  NOVA-SDK's `nova-conformance` at the pinned commit with the static C runtime, runs it against the mock Bridge
  with `--limits --revoke-self` (every check must pass or skip), and uploads it with its `.sha256` as the
  artifact `nova-conformance-windows-x64`. New docs/HARDWARE_TEST_WINDOWS.md: the PS4 steps of the hardware test
  plan as PowerShell commands (download and `Get-FileHash` checks, sending the ELF and reading the loader's
  output, LAN binding, pairing, conformance with and without `--limits`, events, clean-up, a redaction one-liner),
  with a PS5 variant; NOVA has never run on a PS5. **Build verified and CI smoke test only**: not yet run against
  a console.
- Hardware test (PS4, nexHEN v1.05, firmware 11.00, ELF of `a79baaa`): A13 passed from the home screen. The
  toast showed the same code as the loader's output, `nova.log` said `pairing toast: request returned 0x00000000`,
  and the toast did not stay in the notification list. Not yet tested: during a game, an expired pairing, PS5.
  Docs updated (HARDWARE_TEST_PLAN.md section 10, CAPABILITY_FEASIBILITY.md §4.8, COMPATIBILITY_MATRIX.md,
  SECURITY_THREAT_MODEL.md, README). No code change.
- NOVA-SDK pin moved from `4480563` to `127d6fb` (`NOVA_SDK_COMMIT`, CI `NOVA_SDK_REF`); the
  `nova-watch-windows` job now uses the common ref instead of its own. The SDK commits in between add the
  Winsock TCP transport and `BCryptGenRandom` as the Windows random source, make the client's `receive()` wait in
  100 ms slices so `close()` ends it, and make the mock Bridge half-close and drain before closing. No change to
  the protocol, the test vectors or the crypto on POSIX or the consoles; NOVA-HEN needed no code change. The SDK
  is still Apache-2.0 with the same `NOTICE` (THIRD_PARTY_NOTICES.md names the new commit). Host tests (GCC,
  Clang, ASan+UBSan, TSan) and NOVA-SDK conformance passed against it; PS4/PS5 payloads build. `release.yml`
  still names `4480563` and was not changed here, so a release run stops at the SDK commit check until it is
  moved too. **Build verified and host tests only.**
- Pairing toast: its outcome is now logged. In the first PS4 run (nexHEN v1.05, firmware 11.00) the toast never
  appeared while the ELF loader's own notification did, and NOVA ignored the result of
  `sceKernelSendNotificationRequest`, so nothing showed why. Each pairing now adds one `auth` line,
  `pairing toast: request returned 0x<status>`, `pairing toast: skipped (pairing no longer pending)` or
  `pairing toast: skipped (one already in flight)`; the host Bridge logs `pairing toast: not supported on this
  platform`. The line never holds the code or the client name. The call still runs on its own detached thread
  (no stall of the Bridge); the line is written from that thread, and not at all once the Bridge is gone. Same
  for PS4 and PS5. docs/HARDWARE_TEST_PLAN.md A13 says what each outcome means. Tests:
  `pairing_toast_outcome_is_logged_without_the_code`, `pairing_toast_on_the_host_without_a_toast_reports_unsupported`,
  and `pairing_toast_runs_off_the_caller_thread_one_at_a_time` now checks the outcomes. **Build verified and host
  tests only**: the toast still has to be rechecked on a real PS4.
- `nova-watch` on Windows (no WSL): on Windows only this tool builds (the runtime and its tests stay POSIX), and
  it needs a NOVA-SDK with the Winsock transport. The stored credential is encrypted with DPAPI for the current
  Windows account, so the file never holds the device secret in clear; POSIX keeps the owner-only (0600) file.
  New CI job `nova-watch-windows` (MSVC, static C runtime) builds `nova-watch.exe`, runs a smoke test against
  NOVA-SDK's mock Bridge (pairing, events, encrypted store, refusals) and uploads it with its `.sha256` as the
  artifact `nova-watch-windows-x64`. That job used its own NOVA-SDK ref until the pin moved to `127d6fb` (above);
  the commits between the two change no protocol. **Build verified and CI smoke test only**: not yet used
  against a console.
- Transport, closing behaviour changed: the bridge no longer shuts down both directions and closes at once.
  After its last answer (a close frame such as 1009, 1002, 1003, 1007, 1008 or 1001, or an HTTP error) it
  shuts down only its send side (`SHUT_WR`), reads and drops what the client still sends until the client
  closes, 2 s or 1 MiB, whichever comes first, then closes. Closing with unread data sent a reset, and the
  client could lose the close frame or the HTTP answer. The limits are per connection, so the total is bounded
  by `max_connections`; while stopping the drain is cut to 500 ms, so `stop()` stays within about 2 s. The 503
  for a connection over the limit (with `Retry-After`) does only a short read on the accept thread (at most
  50 ms and 16 KiB) before closing, so refused connections cannot hold up accepting. Tests:
  `oversized_frame_sent_in_pieces_gets_1009_without_a_reset`, `refused_connection_gets_503_and_an_orderly_end`
  (both failed before the change). **Build verified and host tests only**: pairing and events still have to
  be repeated on a real PS4.
- Recovery: `/data/nova/.running` now records when the machine started (wall clock minus the monotonic clock). A
  marker from an earlier start means the run was ended by a restart, which is the only way to stop NOVA on a
  console: no safe mode, an info line instead. An unclean end within the same boot, or a marker from an older
  version, still means safe mode. Found in the first PS4 run, where every start after a restart was in safe mode.
  Limit: a jump of the console's clock by more than 60 s between two starts in the same boot (date changed by
  hand, network time correction, or time in rest mode if the monotonic clock pauses there) makes an unclean end
  look like a restart, so no safe mode; on the consoles that only matters for plugin autoload, which is Unsupported.
  Hardware: PS4 (firmware 11.00, nexHEN v1.05), start after a real restart passed (info line, no safe mode); a
  crash within one boot, a clock jump and rest mode not yet tested. The first start after an older version still
  shows safe mode (older marker). Tests: `recovery_marker_from_an_earlier_boot_is_a_restart_not_a_crash`,
  `recovery_marker_of_an_older_version_still_means_unclean`.
- Release workflow (`.github/workflows/release.yml`, `tools/release/make-release.sh`): from a tag
  `v<version>[-suffix]`, runs the CI and assembles both ELFs with their `.sha256`, the licences, the third-party
  notices and notes (hardware results from `docs/releases/<tag>.md`). Dry run unless the repository variable
  `NOVA_PUBLISH_RELEASES` is `true`; then a pre-release after approval of the `release` Environment.
  CI no longer runs on tag pushes by itself (the release workflow calls it).
- Draft 1.2 (NOVA-SDK PROTOCOL.md §10, pin moved to `4480563`; **draft, not released, needs hardware
  test**; protocol v1.0 is not frozen by this):
  - `files.roots`, `files.list`, `files.stat` (`files.read`, scope `READ_FILES`,
    opt-in: in no default, granted when requested) and the event
    `files.roots_changed`. Read-only metadata of roots the platform chose:
    host fixture roots; on PS4 and PS5 the USB roots `/mnt/usb0..7`, available
    only while a drive is mounted, probed at start and every 5 s. A lexical
    path check, then `lstat` per component (a symbolic link is never
    followed), `realpath` equality and an `O_NOFOLLOW` open of the listed
    directory. NOVA's data directory, `/dev`, `/proc`, `/sys`, `/kern` and the
    activators' folders are never shown. No file bytes, no write.
  - `klog.read` (`klog.read`, scope `READ_KERNEL_LOG`, privileged): a TCP client
    of the activator's klog service on `127.0.0.1:3232` feeding a bounded ring
    (2000 lines); never the kernel log device. Started on the first authorized
    read; `CAPABILITY_UNAVAILABLE` while the service is off. On the consoles the
    scope is never granted today (no approval prompt), so the relay never runs.
  - Host: fixture sections `files` and `klog`, `nova-bridge-host --files-dir`
    and `--klog-port`. New test `files_klog`.
  - Pairing acceptance is unchanged.
- v1.1, PS4 and PS5: the pairing code is also shown as an on-screen toast
  (`sceKernelSendNotificationRequest`, declared as in the SDKs' hello_world
  sample; a per-function exception to the header rule, see
  docs/COMPATIBILITY_MATRIX.md). Seen on the home screen of one PS4
  (HARDWARE_TEST_PLAN.md A13); PS5: build verified only. Standard output is still
  required and unchanged; the toast is sent off the Bridge thread, once per
  pairing, only while that pairing is pending, with at most one call in flight;
  a failed or blocked call is dropped silently. The code is never logged. The
  host build has no toast (a test double in the tests).
- Aligned with the NOVA-SDK v1 freeze candidate 2 (pin moved to `4b8f636`;
  PROTOCOL.md, Appendix B now normative):
  - an upgrade request with an `Origin` header is refused with HTTP 403; past
    the connection limit the 503 carries `Retry-After: 1`; `bridge.max_connections`
    is now 8..64;
  - a connection that has not logged in within 30 s is closed (1008 `idle`),
    except while a pairing it began is pending;
  - session expiry is announced: at the end of the lifetime the connection gets
    an id-null `SESSION_EXPIRED`, `session.ended` is published and the connection
    closes (1008 `expired`); before, events just stopped;
  - revocation sends each of the device's connections an id-null
    `UNAUTHENTICATED` before the close; close reasons are exactly `replay`,
    `revoked`, `expired`, `idle` (1001 on shutdown);
  - a second `auth.pair.begin` while one is pending: `CONFLICT` with
    `details.retry_after_ms`;
  - string limits in params count Unicode code points, not bytes;
  - `client_name` loses control and bidi characters before it is printed with
    the pairing code, logged or stored;
  - a job's `result` only for sessions holding the scope of the method that
    started it (`jobs.get`, `jobs.list`, `job.*` events); `jobs.cancel` needs
    that scope too;
  - `profiles.list` answers `active_profile` (was `active`), `profiles.apply` /
    `profiles.reset` answer `{active_profile}`, `notifications.acknowledge`
    answers `{id, acknowledged}`, `jobs.list` returns every kept job without
    pagination, `auth.devices.list` leaves out revoked devices,
    `diagnostics.getLogs` reports `trace` lines as `debug` and accepts only
    `debug|info|warn|error` as filter.
- `nova-bridge-host --session-ttl-ms N`: host-only test flag for a short session
  lifetime (conformance `session.expiry`); not compiled into the console builds.
- Appendix B list bounds: at most 100 kept jobs (the oldest finished one is
  dropped first; with 100 unfinished jobs a new one is refused as unavailable),
  64 plugins, 32 profiles (the default plus the first 31 by file name) and 100
  notifications; an item over 2 KiB is skipped (plugins, profiles) or has its
  text cleaned and clipped (job errors, notifications). A `client_name` left
  empty by cleaning is `INVALID_REQUEST`.
- PS4/PS5: the pairing code is printed only while the payload's standard output
  is a connected socket (the loader's connection); otherwise pairing is refused
  (`CAPABILITY_UNAVAILABLE`), so the code never reaches klog, a console device
  or a file. Docs: threat model L3 to L5, and how to reset all pairings.
- NOVA-SDK pin moved to `0ca5372` (NOVA-SDK v1, now Apache-2.0; notice in
  `THIRD_PARTY_NOTICES.md`). Aligned with its PROTOCOL.md:
  - a session may revoke its own device without `ADMIN_OPERATIONS` (§4.2), so
    a client can unpair itself on the consoles; another device still needs it;
  - check order per §3.1: `CAPABILITY_UNSUPPORTED` before `PERMISSION_DENIED`
    before `CAPABILITY_UNAVAILABLE`; a message on an expired session's
    connection closes it before any limit is applied;
  - unknown names in `requested_scopes` are ignored instead of rejected; a list
    of only unknown names requests no scope; absent or empty requests the
    default grant (§4.1);
  - a subscribe that would exceed 64 patterns fails with `INVALID_REQUEST` and
    leaves the set unchanged (was: truncated to 64) (§8).
- Fix: events published concurrently (for example by the job worker and a
  connection) could reach a client out of `seq` order; event numbering and
  sending are now serialized.
- The manifest no longer claims `events.system.health_changed`: NOVA never sent
  it. It is now reported unsupported; apps poll `system.getHealth`.
- CI and `BASELINE_BUILDS.md` run the conformance tool without
  `--approve-elevated`, as on a console. The hardware test plan runs it with
  `--revoke-self`.
- `tools/nova-watch`: host tool that pairs (code from stdin) or logs in with a
  stored credential (written owner-only), subscribes to every event and prints
  each as one JSON line; used by step A5 of the hardware test plan. Tested
  against `nova-bridge-host` (`tests/test_watch_tool.py`).
- Fix: a second copy that cannot bind the Bridge port no longer removes the
  running copy's `.running` marker on exit, so an unclean end of the running
  copy still means safe mode at the next start.
- `docs/HARDWARE_TEST_PLAN.md`: the step-by-step PS4/PS5 hardware test plan
  with a results template (nothing has run on a console yet). CI's console job
  now publishes each ELF with its SHA-256 as an artifact.
- Bridge emits `session.started` and `session.ended` (`{session_id, device_id}`);
  the manifest reports `events.session.started` / `events.session.ended`
  supported. `sessions.list` now lists only valid sessions (no connections
  without login, none expired or revoked), always with `device_id`,
  `client_name`, `client_kind`, and `started_at` = login time; the extra
  `authenticated` field is gone. `device.disconnected` is now also published
  when a revocation, replay check or expiry ended the connection.
- Docs and console messages present the product as the NOVA Runtime: not a
  homebrew enabler or activator, running on a console already in homebrew state
  by any activator, and depending on none. The repository slug `NOVA-HEN` and the
  `nova-hen-*.elf` file names stay (legacy).
- PS4 and PS5 payload builds (`nova-hen-ps4.elf`, `nova-hen-ps5.elf`) with the
  public ps4-payload-sdk v0.9 and ps5-payload-sdk v0.50 releases
  (`cmake/toolchains/ps4.cmake`, `ps5.cmake`); separate backends using only
  SDK-declared libc/POSIX calls; everything else reports Unsupported. The PS4
  one has run on one console (HARDWARE_TEST_PLAN.md §10); PS5: build verified
  only.
- File helpers in plain POSIX instead of `std::filesystem` (the payload libc
  lacks symbols libc++'s filesystem needs).
- CI: console cross-build job with pinned, checksummed SDK releases;
  NOVA-SDK conformance checks against the host Bridge.
- Bridge, per the decided contract: `auth.devices.revoke` returns the revoked
  `device_id` and answers before closing the device's connections (also the
  caller's); an unknown or expired `pairing_id` on `auth.pair.complete` is
  `NOT_FOUND` and no longer counts as a failed attempt.
- Random source probed at start: without it the Bridge refuses pairing and
  login (`CAPABILITY_UNAVAILABLE`) and reports a failing `rng` health check.
- Docs: minimum capability set for OrbisLink and OrbisLinkTV in
  `docs/COMPATIBILITY_MATRIX.md`.
- NOVA-SDK pinned by commit (`NOVA_SDK_COMMIT`, CI `NOVA_SDK_REF`), now
  `608526d` (MAC with `mac` last, `SESSION_EXPIRED`, params schema).
- Session expiry per the hardened contract: the signature is checked first; a
  correctly signed request after expiry gets `SESSION_EXPIRED` and is not
  executed; the next message closes the connection; no events after expiry.
- `events.subscribe` / `events.unsubscribe` answer `{"subscribed": [...]}` (was
  `subscriptions`) and take 1..32 patterns.
- Docs: architecture, security threat model, compatibility matrix, baseline
  builds, third-party notices; example config and profiles.

## 0.1.0 — 2026-12-11

- NOVA Bridge server implementing PROTOCOL.md v1.0: WebSocket transport (POSIX
  sockets, thread per connection, bounded), pairing with a 6-digit console code
  (3 attempts, 120 s), persisted device registry, login proof, session key,
  per-message seq/MAC with `REPLAY_DETECTED`, scopes with console approval for
  `MANAGE_PLUGINS` / `ADMIN_OPERATIONS`, capability manifest from provider
  declarations, rate limits, 256 KiB / 64 in-flight limits, events with
  monotonic seq and subscriptions.
- Services: structured logging with redaction and rotation, versioned config with
  validation and migration, event bus, JobManager with persistence and
  idempotency, transactional profiles, plugin health and quarantine, recovery,
  transactional update staging, telemetry with quality, diagnostics reports.
- Simulated host platform driven by JSON fixtures; `nova-bridge-host`.
- Tests: unit, security, transport and NOVA-SDK client integration (host only).
