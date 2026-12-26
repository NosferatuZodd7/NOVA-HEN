# Hardware test plan (PS4 and PS5)

The NOVA Runtime has run on one PS4, in part each time ([section 10](#10-runs-so-far)),
and never on a PS5. Every console statement in this repository is still "Build
verified" (the payloads compile and link) until a row meets [section 6](#6-what-counts-as-verified). This plan is the step-by-step run on a real PS4 and a real PS5 that turns
a row into **Device verified**, per console. Run it on each console separately
and fill in one results sheet per console ([section 8](#8-results-template)).

What this plan does not contain: any step that puts a console into homebrew
state. The NOVA Runtime is not an activator and does not include one. If the
console is not already in homebrew state by an activator you use, stop here.

Examples use documentation addresses only: the PC is `192.0.2.10`, the PS4
`192.0.2.20`, the PS5 `192.0.2.21`. Replace them with your own when running,
never in anything you share ([section 9](#9-privacy-when-reporting)).

## Per-console values

| | PS4 | PS5 |
|---|---|---|
| ELF to send | `nova-hen-ps4.elf` | `nova-hen-ps5.elf` |
| CI artifact | `nova-hen-ps4-elf` | `nova-hen-ps5-elf` |
| Payload SDK (build) | ps4-payload-sdk v0.9 | ps5-payload-sdk v0.50, start-up code of `dfcd88c` |
| SDK deploy tool (optional) | `orbis-deploy` | `prospero-deploy` |
| Start banner | `NOVA Runtime (PS4): Bridge listening on port 7710` | `NOVA Runtime (PS5): Bridge listening on port 7710` |
| Platform in the log | `ps4` | `ps5` |

Both use the data directory `/data/nova` and TCP port 7710. Never send one
console's ELF to the other.

## 1. Prerequisites

### 1.1 Console

- A PS4 or PS5 you own, already in homebrew state by any activator (GoldHEN,
  etaHEN, nexHEN or another). Write down the activator and its version.
- A private network you control (home LAN). No guest or public Wi-Fi, and no
  router port forwarding to the console.
- No autoload of NOVA configured in the activator during the test, so that a
  reboot always ends it.

### 1.2 A way to load an ELF

The activator provides this; NOVA does not. What matters for this plan is what
the loader offers, not which activator it comes from:

| Loader kind | How the ELF gets there | Can the plan be completed? |
|---|---|---|
| Network ELF loader | The PC sends the file over TCP to the port the activator documents. Use that port. For reference, the payload SDKs' deploy tools default to 9021, the port of the ELF loader their samples target; other loaders listen elsewhere. | Yes, if the loader sends the payload's output (stdout and stderr) back over the same connection. |
| On-console menu loader | The ELF is picked from console storage or USB. | Only in part: start-up can be checked through the log file, and the pairing code should be on the TV only (A11). If no toast shows, every pairing step is **Blocked**. |

Use the loader the activator already runs, and only that one: do not start a
second ELF loader of your own. Two loaders on one console can both claim the
port, and each send may reach either of them. For example, nexHEN runs its ELF
loader on 9021 and a BIN loader (PS4) on 9090 (nexHEN `README.md`, Ports). Send
the ELF to 9021. Do not use the activator's payload folder or menu: a payload
started that way has no output reaching the PC.

The pairing code is printed on the payload's standard output, which a network
loader usually sends back to the PC. Since v1.1 NOVA then also shows the code as
an on-screen toast while the pairing is pending (needs hardware test before
release: A13). Without that connection the code is on the TV only (draft 1.2,
not tried on any console: A11, A20). It never writes it to klog
(klog is commonly readable from the LAN).

### 1.3 Activator services used by the plan

- File access to `/data/nova` (usually the activator's FTP server; port as the
  activator documents it, OrbisLink's default is 2121): to read the log, edit
  `config.json` and clean up.
- A klog viewer, if the activator has klog (OrbisLink's Logs page works): to
  confirm NOVA writes nothing there.

### 1.4 PC

- Linux or macOS (on Windows, WSL). `socat`, or the payload SDK's deploy tool
  (it runs `socat`), and `sha256sum` (macOS: `shasum -a 256`). On Windows
  without WSL: [HARDWARE_TEST_WINDOWS.md](HARDWARE_TEST_WINDOWS.md), the same
  steps as PowerShell commands, with the two tools below from CI.
- `nova-conformance`, built from the NOVA-SDK commit this repository pins
  (`NOVA_SDK_COMMIT` in `CMakeLists.txt`), as CI does:

  ```sh
  git -C nova-sdk checkout <NOVA_SDK_COMMIT>
  cmake -S nova-sdk -B build-sdk -DCMAKE_BUILD_TYPE=Release -DNOVA_BUILD_CONFORMANCE=ON \
    -DNOVA_BUILD_TESTS=OFF -DNOVA_BUILD_EXAMPLES=OFF -DNOVA_BUILD_MOCK_BRIDGE=OFF -DNOVA_BUILD_C_API=OFF -DNOVA_INSTALL=OFF
  cmake --build build-sdk -j2 --target nova-conformance
  ```

  On Windows without WSL: `nova-conformance.exe` from the CI artifact
  `nova-conformance-windows-x64` of the same run as the ELF (built from the
  pinned commit; check it against its `.sha256`). Build verified and
  smoke-tested in CI against the mock Bridge; not yet run against a console.

- `nova-watch` from a host build of this repository (`build/nova-watch`; built
  when the NOVA-SDK client is available, which is the default). It pairs or logs
  in, subscribes to every event and prints each as one JSON line. On Windows
  without WSL: `nova-watch.exe` from the CI artifact `nova-watch-windows-x64`
  (check it against its `.sha256`); the same commands, and the `--store` file
  is encrypted for your Windows account (DPAPI) instead of being an owner-only
  JSON file. Build verified and smoke-tested in CI against the mock Bridge;
  not yet used against a console.
- OrbisLink built with `-DORBISLINK_WITH_NOVA=ON` at the same NOVA-SDK commit
  (client and Bridge on different SDK commits may not accept each other's
  message signatures).

### 1.5 The ELF and its checksum

From CI: open the CI run of the commit under test, section **Artifacts**, and
download `nova-hen-ps4-elf` or `nova-hen-ps5-elf`, or
`gh run download <run-id> -n nova-hen-ps5-elf`. The zip holds the ELF and
`nova-hen-ps5.elf.sha256`. GitHub keeps artifacts for a limited time; rebuild
locally when one has expired.

From a local build (commands in [BASELINE_BUILDS.md](BASELINE_BUILDS.md)):
the file is `source/platform/ps5/nova-hen-ps5.elf` in the build directory
(`ps4` likewise). Create its checksum file with
`sha256sum nova-hen-ps5.elf > nova-hen-ps5.elf.sha256`.

Check, in the folder that holds both files:

```sh
sha256sum -c nova-hen-ps5.elf.sha256     # expect: nova-hen-ps5.elf: OK
file nova-hen-ps5.elf                    # expect: ELF 64-bit LSB pie executable, x86-64 ...
```

On macOS use `shasum -a 256 -c`. Record the commit and the full checksum in the
results, and send exactly that file.

## 2. Loading and first signs

| ID | Step | Expected |
|---|---|---|
| L1 | Start the activator's loader as it documents. Send the ELF from terminal **A** and keep it open: `prospero-deploy -h 192.0.2.21 -p <loader port> nova-hen-ps5.elf`, or the same with `socat -t 9999999 - TCP:192.0.2.21:<loader port> < nova-hen-ps5.elf` (`orbis-deploy` and `192.0.2.20` for the PS4). | Terminal A shows the lines below. |
| L2 | Read terminal A. | Log lines (timestamps differ, order may vary), then the banner:<br>`... info [runtime] NOVA runtime ready on platform ps5 (unlisted)`<br>`... info [transport] listening on 127.0.0.1:7710`<br>`NOVA Runtime (PS5): Bridge listening on port 7710`<br>`unlisted` is expected: the payload cannot read the firmware version ([COMPATIBILITY_MATRIX.md](COMPATIBILITY_MATRIX.md)). |
| L3 | If start-up fails instead. | One line and the payload exits: `NOVA: runtime failed: <reason>` or `NOVA: bridge failed: <reason>`. Record it (redacted) as Fail. |
| L4 | From the PC, try `192.0.2.21:7710` (for example `orbislink-cli services --host 192.0.2.21`). | NOVA does **not** answer: by default it binds `127.0.0.1` only. |
| L5 | List `/data/nova` with the activator's file access. | The files below; nothing written anywhere else. |
| L6 | Read `/data/nova/logs/nova.log`. | The same log lines as terminal A (`... info [runtime] ...`, `... info [transport] ...`), without the banner: `NOVA Runtime (PS4/PS5): Bridge listening on port 7710` and the L3 failure lines are printed straight to the loader's output, not through the logger (`source/platform/ps4/main.cpp:27-35`, same for ps5). This is also how to check start-up with a loader that shows no output: there, the `listening on` line stands in for the banner. |

Files NOVA writes, all under `/data/nova` (some appear only once used):

| Path | Content |
|---|---|
| `config.json` | Settings; written with defaults on first start. `config.json.broken` only if it was ever unreadable |
| `recovery/config.json.last-good` | Last config that loaded |
| `.running` | Present while NOVA runs; left behind by an unclean end |
| `.lock` | Empty; locked while NOVA runs, so that a second copy ends at once. It stays, and that means nothing |
| `devices.json` | Paired devices **with their secrets**: never share it |
| `logs/nova.log`, `nova.log.1` ... `.3` | Log, rotated at 1 MiB |
| `jobs.json`, `diagnostics/report-*.json` | Jobs and diagnostic reports (the conformance run creates some) |
| `profiles/`, `plugins/state.json`, `updates/` | Profiles, plugin state, staged updates |

### Stopping it

- NOVA stops cleanly on SIGTERM or SIGINT: it closes clients with code 1001,
  logs `stopped cleanly` and removes `/data/nova/.running`.
- A console has no shell to send a signal from. If the activator has a
  function that ends a payload process, use it and note what it says it sends.
  Otherwise reboot or power off the console: the payload is not installed and
  starts again only when sent again.
- After an unclean end within the same boot of the console (kill without the
  signals above, crash) the next start logs
  `previous run did not shut down cleanly: safe mode`, and `system.getHealth`
  reports `recovery` degraded. That is expected, not a failure. On the
  consoles it only skips plugin autoload, which is Unsupported there anyway,
  and it clears after a clean stop.
- After a restart or power cycle of the console the next start logs
  `previous run ended with a restart of the machine` instead, with no safe
  mode: `/data/nova/.running` records when the console started, and a marker
  from an earlier start is not a crash (PS4: passed after a real restart,
  section 10; a crash within one boot, a clock jump and rest mode not yet
  checked on hardware). The first start of this version after an older one
  still shows safe mode: the older marker has no start time. A jump of the console's clock by more than
  60 s between two starts in the same boot (date changed by hand, network
  time correction, time in rest mode) makes an unclean end look like a
  restart: no safe mode then.

### If it crashes or the console hangs

Power the console off the usual way (hold the power button if it does not
respond) and start it again. Nothing of NOVA stays in memory, and nothing
persists beyond the files above. Save terminal A's output and
`logs/nova.log*` for the report (redacted, [section 9](#9-privacy-when-reporting)).
To reset NOVA completely, delete `/data/nova` while NOVA is not running.

## 3. Network exposure: LAN binding for the test

Steps from the PC need the Bridge on the LAN, which is off by default. Protocol
v1 has no TLS: anyone on the same network can read the traffic, and a passive
observer of a pairing learns the device secret
([SECURITY_THREAT_MODEL.md](SECURITY_THREAT_MODEL.md)). Enable it only on the
private network from 1.1, only for the test.

| ID | Step | Expected |
|---|---|---|
| N1 | Stop NOVA. Download `/data/nova/config.json` (the first start created it). | |
| N2 | In `"bridge"`, set `"lan_enabled": true` and set `"lan_bind_address"` to the console's own IPv4 address, for example `"192.0.2.21"`. Leave `"port": 7710`. | The default `"0.0.0.0"` would listen on every interface. |
| N3 | Upload it back and send the ELF again. | `... warn [transport] LAN access enabled: traffic is not encrypted (no TLS in protocol v1)` and `... info [transport] listening on 192.0.2.21:7710`. An invalid value is replaced by its default with a `[config]` warning: a mistyped address means `0.0.0.0`, so read the `listening on` line. An address the console does not have makes start-up fail with `cannot listen on ...`. |
| N4 | From the PC: `orbislink-cli services --host 192.0.2.21`. | The NOVA Bridge on 7710 answers. |
| N5 | After the test: stop NOVA, set `"lan_enabled": false` (or delete `config.json`, which resets every setting on the next start), start it again. | `listening on 127.0.0.1:7710`, no LAN warning; N4 no longer reaches it. |

Config changes take effect only on the next start. Keep a copy of the original
file; a file that does not parse is replaced by the last good copy at start.

## 4. Protocol checks from a PC (nova-conformance)

Use two terminals: **A** shows the payload's output (section 2), **B** runs the
tool. Do not pair anything else while it runs: one pairing at a time.

```sh
nova-conformance ws://192.0.2.21:7710/nova/v1 --code-stdin
```

When the tool asks for the code ("shown on the console"), read it in terminal
A: `NOVA pairing code for 'nova-conformance': <6 digits>`. Type it in B within
120 seconds (the pairing expires).

Flags on hardware:

| Flag | Use on a console |
|---|---|
| `--code-stdin` | Yes. Prefer it to `--code-file`, which takes the last 6-digit number in a file and could pick up a number from a log line. |
| `--limits` | Safe, but disruptive: connections until the Bridge refuses one (it must accept 8, then answer HTTP 503 with `Retry-After`), an oversized frame, 30 pipelined requests, a burst past the rate limit, then wrong pairing proofs and wrong logins. The last two block pairing **and** login from the PC's address for about a minute (5 failed attempts per minute per address). Other addresses are not affected and nothing persists across a restart. Terminal A shows a few more pairing-code lines meanwhile; they need no input. Run once without it, then once with it, and wait two minutes before pairing OrbisLink from the same PC. |
| `--revoke-self` | Yes. At the end the tool revokes its own device, which needs no scope (PROTOCOL.md 4.2), checks that its other connection gets an id-null `UNAUTHENTICATED` before the close (`auth.revoke_notice`), and that another device's revocation is refused (`PERMISSION_DENIED`: the consoles never grant `ADMIN_OPERATIONS`). It removes the `nova-conformance` pairing from use; the entry stays in `devices.json` marked revoked. |
| `--json` | Optional, for a report file. |

Expected: exit status 0 and **0 failed**. Expected skips on a console:

| Check | Why |
|---|---|
| `limits.in_flight` | Never observable from outside (same on the host). |
| `capabilities.unavailable_rejected` | No capability is supported but unavailable on the consoles; if one is, the check runs and must pass. |
| `session.expiry` | Runs only when the session lifetime is at most 15 s; NOVA's is 1 h (A12 checks it by hand). |
| `klog.read` (draft 1.2) | `READ_KERNEL_LOG` is privileged and the consoles grant no privileged scope. `klog.check_order` must still pass (`PERMISSION_DENIED`). |

`capabilities.unsupported_rejected`, skipped on the host, should run and pass
on a console: games and plugins are Unsupported there. With `--limits
--revoke-self`, the passed count is therefore expected to be one more than the
host reference run of the same tool build ([BASELINE_BUILDS.md](BASELINE_BUILDS.md):
77 passed, 4 skipped, so 78 passed and 3 skipped on a console). Record any
difference as a finding. Without `--limits` the `limits.*` checks do not run
(host: 69 passed, 3 skipped). Besides the main pairing, the tool begins a few
pairings that it never completes (`pairing.*` checks); their code lines in
terminal A need no input.

With the draft 1.2 checks the tool pairs a second device (asking for
`READ_FILES` and `READ_KERNEL_LOG`), so `--code-stdin` asks for a code twice:
each time read the newest code line in terminal A. The draft checks change the
counts above; compare with the host reference in
[BASELINE_BUILDS.md](BASELINE_BUILDS.md) instead, and expect the `files.*`
checks to run against the USB roots (with no drive inserted every root is
unavailable and `files.unavailable_root` still runs).

Each run pairs new `nova-conformance` devices and, with `--revoke-self`,
revokes them at the end. Revoked entries and some diagnostic reports stay behind;
[section 7](#7-clean-up) removes them.

## 5. App checks

### 5.1 OrbisLink (desktop)

The OrbisLink CLI and app say the console "shows" the code. With NOVA the code
is in terminal A (section 1.2); since v1.1 also on the TV as a toast (A13,
not yet verified).

| ID | Step | Expected |
|---|---|---|
| A1 | `orbislink-cli services --host 192.0.2.21` | The environment, the activator's services as they answer, and the NOVA Bridge on 7710. |
| A2 | Pair: `orbislink-cli nova-pair --host 192.0.2.21` and type the code from terminal A, or in the app: Settings → Consoles → *Status of the console in use* → **Pair with NOVA…**. | Paired. Terminal A shows the code line (only while terminal A's connection is open, A11); `nova.log` shows `pairing started` and `device paired`, never the code. |
| A3 | Pairing errors: a wrong code; three wrong codes; waiting more than 120 s. | "Wrong code" (the pairing stays); cancelled after three; expired. Each wrong code counts towards the per-address limit. |
| A4 | Status: `orbislink-cli nova-status --host 192.0.2.21`, and the app's **NOVA** line. | Login works. Manifest: `games.*` and `plugins.*` Unsupported; `telemetry.metrics` with NOVA's own metrics only; `events.session.started`, `events.session.ended`, `events.device.connected`, `events.device.disconnected` supported. No privileged scope (`MANAGE_PLUGINS`, `ADMIN_OPERATIONS`) is granted: the consoles have no approval prompt. |
| A5 | Events, in terminal B: `nova-watch --host 192.0.2.21 --store nova-watch.json --pair` and type the code from terminal A (later runs: the same without `--pair`). Then log a second client in and out: `orbislink-cli nova-status --host 192.0.2.21`, or a second `nova-watch` with the same `--store` stopped with Ctrl-C. | One JSON line per event: `device.connected {device_id, client_name, client_kind}`, then `session.started {session_id, device_id}`; on close `session.ended` with the same `session_id`, then `device.disconnected`. `seq` rises but may skip numbers: it counts every event of the Bridge, including the `hello` each new connection gets, not only those sent to this client (NOVA-SDK PROTOCOL.md §2). `nova-watch.json` is created owner-only (0600; with `nova-watch.exe`, encrypted for your Windows account) and holds the device secret: never share it. Nothing secret is printed. Stop with Ctrl-C (exit status 0). |
| A6 | Log: watch terminal A and `logs/nova.log` during A2 and A4; keep the activator's klog viewer open. While OrbisLink shows the console it asks the Bridge for its greeting once a minute (`nova_probe`, no login), so `nova.log` also shows a connection from the PC opening and closing each minute: expected. A PC build of OrbisLink with NOVA support that still holds a pairing this console no longer has (`devices.json` deleted, or a pairing made with another copy of NOVA's data) tries one login when it notices the Bridge: `nova.log` shows `login failed from <PC address>`. Use **Forget the pairing** in OrbisLink and pair again. The published OrbisLink builds have no NOVA login. | NOVA's lines (connections, logins, pairing) appear in both, with the client's address and name (redact them). The pairing code appears only in terminal A: **never** in `nova.log` or klog. |
| A7 | Revoke: read the conformance run's `auth.revoke_self` and `auth.revoke_other_denied` results (section 4, `--revoke-self`); the tool revokes its own device with `auth.devices.revoke`, then tries another device's id. | `auth.revoke_self` passes: the answer `{"revoked": "<device_id>"}` comes first, then that device's connection closes (1008) and its next login is refused (`UNAUTHENTICATED`). `auth.revoke_other_denied` passes: another device needs `ADMIN_OPERATIONS`, never granted on a console. OrbisLink and `nova-watch` have no revoke command; to remove their pairings, stop NOVA and delete `/data/nova/devices.json` (every pairing goes; section 7). OrbisLink's **Forget the pairing** only drops the PC's copy. |
| A8 | Rest mode and wake: with NOVA running and a client logged in, put the console in rest mode, wait one minute, wake it (controller, or Remote Play wake from OrbisLink). | Not known yet; record what happens. Does 7710 answer after wake (A1)? Does `nova-status` log in? Is terminal A's connection still open? What does a running `nova-watch` print (its state lines show a drop, reconnecting and logging in again)? Any new lines in `nova.log`? If NOVA is gone, send it again: expect the safe-mode line (section 2) and pairings still in place. Remote Play wake never depends on NOVA. Since the listener self-heal (build verified only), a listening socket that fails is opened again on the same port with backoff (250 ms up to 8 s): look for `listener failed (...); opening it again` and `listening again on ...` in `nova.log`, and for the `listener` check of `system.getHealth` (`degraded` meanwhile, `ok` after). |
| A9 | Beside the activator's services: with its FTP, installer, klog and ELF loader running, use each once (FTP listing, installer status, klog output, loader accepting the ELF in L1) while NOVA runs. | All keep working. NOVA uses only TCP 7710; OrbisLink's defaults for the others are FTP 2121, installer 12800, klog 3232 or 9081, ELF loader 9021, BIN loader 9090 (PS4). NOVA never touches the activator's files. |
| A11 | Pairing without the loader's connection (draft 1.2; needs hardware test): close terminal A (Ctrl-C), then pair twice from OrbisLink or `nova-watch --pair`. If the activator also offers a way to start a payload whose output reaches no PC (autoload, a loader without output), repeat with it. | The code is on the TV only, `NOVA pairing code: <6 digits> (for '<client>')`, and pairs. `nova.log` shows `pairing started for client '...', code on the screen only` and `pairing toast: request returned 0x00000000`, never the code; klog neither. The very first attempt may still say that the code went to the loader's output (no `on the screen only`) if the PC had not told the console yet: its toast shows the code all the same; record it. If the toast call fails or hangs, the app says that the screen did not show the code and nothing is paired ([SECURITY_THREAT_MODEL.md](SECURITY_THREAT_MODEL.md), "Pairing on the screen"). |
| A12 | Session expiry (optional, about 65 minutes): keep a logged-in `nova-watch` running, and a second one started a few minutes later. | After one hour the first one's state lines show a drop, reconnecting and logging in again (the server sent an id-null `SESSION_EXPIRED`, then closed with 1008 `expired`); the second prints `session.ended` for the first one's old `session_id`. |
| A13 | Pairing toast (v1.1; needs hardware test before release): repeat A2 from the home screen, then during a game; also let one pairing expire (A3). Afterwards open the console's notification list. | A toast `NOVA pairing code: <6 digits> (for '<client>')` with the same code as terminal A, once per pairing, while it is pending. Record whether it shows during a game and whether it stays in the notification list. NOVA keeps answering while the toast shows (no stall). The code is never in `nova.log` or klog. If no toast appears, pairing still works from terminal A. So far (PS4, nexHEN v1.05, section 10): the first two rounds showed no toast from the home screen, while elfldr's own notification did (cause not known; that build did not log the result of the call). The next round, with the build that logs it, showed the toast from the home screen with `request returned 0x00000000`; it did not stay in the notification list. The notification call itself did not change between those builds. Since then each pairing adds one line to `nova.log` and terminal A, after `pairing started`: `... info [auth] (p-<id>) pairing toast: <outcome>`, never with the code or the client name. Record the outcome. `request returned 0x00000000`: the system accepted the request; if no toast showed anyway, the cause is on the system or activator side (notification settings, the activator), not a refused call. `request returned 0x<8 hex digits>` other than zero: the call was refused; record the code exactly. `skipped (pairing no longer pending)`: the pairing was completed, cancelled or expired before the toast thread ran, so nothing was sent. `skipped (one already in flight)`: an earlier toast call has not returned yet (a wedged call); nothing was sent. `skipped (no thread could start)`: the payload could not start a thread; nothing was sent. No `pairing toast:` line at all: an older build. |
| A14 | **Blocked, do not run**: a stuck USB drive no longer keeps NOVA from answering or stopping in the host tests ([SECURITY_THREAT_MODEL.md](SECURITY_THREAT_MODEL.md), residual risks), but that change waits for the maintainer's review. What unblocks this step: that review approved, and a test build that has the change. Until then `files` stays `false`. Then: files metadata (draft 1.2, not released, off by default; needs hardware test): stop NOVA, set `"features": {"files": true}` in `config.json` (N1–N3 way), start it, then run section 4 once with no USB drive, then once with a FAT32 or exFAT drive in the first USB port holding a folder, a few files and a file name with non-ASCII characters. Between the two, remove and insert the drive with a `nova-watch` running. After pulling the drive out in the middle of a listing, put another drive in the same port. | Without a drive: `files.roots` lists `usb0`..`usb7`, all `available: false`; `files.list` on one is `CAPABILITY_UNAVAILABLE`. With a drive: one root turns `available: true` within about 5 s and `nova-watch` prints `files.roots_changed`; that root has `free_bytes` close to the PC's view of the drive's free space; `files.*` checks pass; names, sizes and times match the PC's view of the drive. NOVA stays responsive while listing. Pulling the drive out in the middle of a listing leaves NOVA answering, the root `available: false`, and NOVA can still be ended. The other drive in that port turns the root `available: true` within about 5 s; if it stays `false`, a call on the old drive is still stuck: a known limit, not a failure. Record it, and whether the root comes back by itself, after NOVA starts again, or only after the console does. Nothing outside the drive is reachable. Record which `usbN` the port maps to. Set `files` back to `false` afterwards; with it off the manifest has `files.read` unsupported (`off by default: set features.files ...`). |
| A15 | Kernel-log relay (draft 1.2; needs hardware test): with the activator's klog service on and off, check the manifest from A4. | `klog.read` is supported, `READ_KERNEL_LOG` is not granted (privileged), `klog.read` answers `PERMISSION_DENIED`, and NOVA opens no connection to port 3232 (the activator's klog viewer keeps all its lines). Anything else is a finding. With A17 on (the scope approved on the TV), `klog.read` lines carry `redaction: "v1"`: no address, MAC, account or path is readable in them (only tags like `<ipv4>`), and lines over 1024 code points read `<withheld>`. |
| A16 | Console notices (draft 1.2, off by default; needs hardware test): stop NOVA, set `"features": {"notify": true}` in `config.json` (N1–N3 way) and start it. (1) On the home screen, run section 4 once with `--limits`. (2) Wait one minute, start a game, run it again. (3) Pair a device (A2) right after, still within the minute. Then set it back to `false` and run section 4 once more. | (1) The manifest has `console.notify` supported. Exactly three toasts: `NOVA (nova-conformance-draft): nova-conformance test notice`, then two `... rate check`; the fourth in the minute is refused (`notify.rate_limit` passes with `RATE_LIMITED`). `notify.private` passes and no toast shows an address. (2) The same three; record whether each shows during a game. `notify.send` SKIP with `RATE_LIMITED` means the minute was not over: at most 6 toasts in 60 s for the whole console, whatever the device. (3) The pairing toast shows as in A13. `nova.log` has one `notice from d-... (<n> code points): request returned 0x<8 hex digits>` line per toast, never the text; record any value other than `0x00000000`. `BACKEND_ERROR` means the console refused the call or did not return in 2 s: record the log line, and that NOVA keeps answering. With the feature off: `notify.check_order` passes with `CAPABILITY_UNSUPPORTED` and nothing shows. |
| A17 | Approval by on-screen code (draft 1.2, off by default; needs hardware test): set `"features": {"screen_approval": true}`, start NOVA, run section 4 once. Set it back to `false` afterwards. | The second pairing (it requests `READ_KERNEL_LOG`) shows its code **only** on the TV: `NOVA pairing code: <6 digits> (for 'nova-conformance-draft'; approves READ_KERNEL_LOG)`; terminal A shows no code line for it. Type the TV's code when the tool asks. `approval.code_shown_on` and `approval.screen_grants` pass, and `klog.read` runs (A15 then applies with the scope granted). If no toast shows, the pairing fails (expected: approval fails closed); record it. |
| A18 | Discovery probe (draft 1.2, off by default; needs hardware test): set `"features": {"discovery": true}`, start NOVA, run section 4 once (the second pairing asks for `READ_DISCOVERY`), then set it back to `false`. Save the `discovery.probe` line of the conformance output only after reading it through. | The manifest has `discovery.probe` supported. `discovery.check_order`, `discovery.granted`, `discovery.probe` and (with `--limits`) `discovery.rate_limit` pass. The nine `sysctl.*` keys are `ok` or `missing` (each is evidence for this firmware); `firmware`, `temperature.*` and `title.*` are `missing` in this build. No value holds an address, a MAC, a serial number, an account or a path (only tags like `<mac>`). `nova.log` has one `probe for d-...` line with key statuses and no values. With the feature off: `discovery.check_order` passes with `CAPABILITY_UNSUPPORTED`. |
| A19 | Free disk space (draft 1.2, off by default; needs hardware test): stop NOVA, set `"features": {"disk_space": true}` in `config.json` (N1–N3 way), start it, and run section 4 once: the `space.disks` line names the disks that are there. For the numbers use an app that shows them. (1) Write down the free space the app shows for each disk and what the console's Settings > Storage shows. (2) With a USB drive or an external disk plugged in, check it too; then remove it the safe way and check again. (3) Send a file of about 1 GB to `/data` over FTP, check again, delete it, check again. Then set `disk_space` back to `false`. | (1) Write both down. On a PS4, Settings > Storage does not count the files in `/data` (seen in section 10), so it may show more free space than the app: that is not a failure. (3) is what decides. On a PS5 it is not known: if the two differ by more than 10 %, the step stays open until the difference is explained. (2) The drive that was removed says "not available" or is no longer listed (OrbisLink gives an empty USB port no line), never 0 and never the internal disk's number; NOVA keeps answering. (3) The internal disk's free space falls by about 1 GB and comes back: this is the main proof. `space.needs_login`, `space.params` and `space.disks` pass. `internal` is never "not available"; if it fails, record the `disk_space` line of `nova.log` (it says where the system has it mounted). Stop if a number never moves, if a disk that is not there shows one, or if NOVA stops answering. With the feature off: `space.unsupported` passes. |
| A20 | Two apps on one NOVA (draft 1.2; needs hardware test; about 5 minutes). (1) With terminal A open, pair the first app (A2). (2) Close terminal A and do not send NOVA again. (3) Pair the second app (OrbisLinkTV once it is wired to NOVA; until then `nova-watch --pair`, which has a name of its own) with the code on the TV. (4) Use both for a minute: status in each and, with A16's or A19's feature on, a notice and the free space. (5) Close one app, then pull the network of the other for ten seconds. (6) Mistype the code three times and start again once. (7) Repeat (3) with a game on. | (3) The TV shows a code with the second app's name, and it pairs. (4) Both work at the same time, each notice with its own app's name. (5) Closing one does nothing to the other; the one cut off comes back by itself without a code. (6) The new code shows at once. (7) Record whether the toast shows during a game: if not, the pairing expires unused, the answer says `screen` and nobody saw the code. Send NOVA again at the end: both apps log in without pairing. |
| A21 | Remote Play registration (draft 1.2, off by default; needs hardware test; the console needs a user with an account id). Stop NOVA, set `"features": {"remote_play": true, "screen_approval": true}` in `config.json` (N1–N3 way) and start it. (1) Run section 4 once and type the code of the TV when asked for it. (2) PS5: with an app that uses `remoteplay.*`, or by hand with the SDK's client: begin, register Remote Play with the PIN, end. (3) Begin, wait 130 s, then try to register with that PIN. (4) Begin and close the app, then try the PIN. (5) Begin and stop NOVA, then try the PIN. Begin again, end NOVA without letting it stop (`SIGKILL`, if a tool on the console can send it), send it again, begin, and try both PINs. (6) Open the console's own Remote Play page with a PIN on it, then begin; look at which PIN is valid. (7) Begin with a game on. (8) With a second user signed in who also has an account: register once for the user in front and once for the other. Never write down an account id or a PIN: only "same as the console shows" or "different". Set both features back to `false`, and remove the test devices in the console's Remote Play settings. | **First thing to know, PS5: whether `sceRemoteplayInitialize` answers a payload at all** (COMPATIBILITY_MATRIX.md, "Per-function exceptions"). If not: `remoteplay.register.begin` answers `CAPABILITY_UNAVAILABLE` after about 3 s, every other `remoteplay.*` does so at once until NOVA starts again, and the rest of NOVA answers and stops as usual; record it, skip (2) to (8). (1) `remoteplay.*` checks pass. The users are those signed in, with the right one in front or none (possible on the home screen): record which; whether the account id is the user's, is `null` or is left out, also for an account activated without the network. PS4: only the users; `remoteplay.register` is unsupported and says why. **First thing to know, PS4: whether `remoteplay.users` answers, says "not found", or ends NOVA**: record which, and stop there if it ends. (2) The notice `NOVA (<app>): Remote Play registration started` before the PIN; the registration works; `end` says `registered: true`. If a registration works and every session is refused, look whether that user is allowed in the console's Remote Play settings, and record it. (3), (4), (5) The PIN is refused; after the kill the old one is refused once the new one is made. (6) Record it. (7) Record whether the notice shows. (8) The user in front registers; record whether the other does. `nova.log` has the `[remote_play]` lines with device ids and status codes, and no PIN, account id or user name: record any code other than `0x00000000`, and for each registration that failed the `console status` and `reason` of its `registration ended` line. Stop if NOVA stops answering, if the console's Remote Play page stops working, or if a session that was on ends. |
| A10 | Second copy: send the ELF a second time while NOVA runs. Then change `bridge.lan_enabled` in `config.json`, send it a third time, and set it back. | Both times the new copy prints `NOVA: runtime failed: NOVA is already running with this data directory; end it first` and exits, without any log line of its own; the first keeps answering (A4), every app stays paired, and the files in `/data/nova` keep their dates except those the first one writes (host test `second_copy_on_the_same_data_leaves_everything_alone`). If the third copy starts, the console's file system has no locks: record it, end NOVA and pair again if an app lost its pairing. If another program holds 7710, NOVA prints `NOVA: bridge failed: cannot listen on <address>:7710: <reason>`: then set `"bridge": {"port": <1024-65535>}` in `config.json` and pass `--nova-port` to OrbisLink and the new port to `nova-conformance`. |

### 5.2 OrbisLinkTV

Once OrbisLinkTV is wired to NOVA: A2, A4, A5 and A6 as a TV client (default
TV scopes). Until then: **Not run**.

## 6. What counts as verified

A row of [COMPATIBILITY_MATRIX.md](COMPATIBILITY_MATRIX.md) becomes Device
verified for a console only from a filled-in results sheet, when the steps that
exercise it pass on that console (the transport and protocol rows need L1–L6,
N1–N5 and a section 4 run with 0 failed). Steps Not run or Blocked leave their
rows as they are. A Fail stays a Fail until a fix is tested again on the same
console. Nothing about one console carries over to the other.

## 7. Clean-up

1. Stop NOVA (section 2). If NOVA stays on the console, turn LAN off (N5).
2. Remove the test pairings, including `nova-conformance` and `nova-watch`:
   reset all pairings as in [SECURITY_THREAT_MODEL.md](SECURITY_THREAT_MODEL.md)
   (L4: delete `/data/nova/devices.json` while NOVA is not running), **Forget
   the pairing** in OrbisLink, and delete `nova-watch.json` on the PC.
3. To remove NOVA completely, delete `/data/nova`. NOVA wrote nothing else.

## 8. Results template

Copy this per console. Placeholders only: never serial numbers, MAC addresses,
console or account IDs, or real IP addresses.

```text
Console:            <PS4 | PS5>, model <model number, no serial>
Firmware:           <x.yy>
Activator:          <name> <version>
Loader:             <network ELF loader | menu loader>, port <as documented>, output forwarded <yes | no>
NOVA-HEN commit:    <40 hex>
ELF:                <nova-hen-ps4.elf | nova-hen-ps5.elf>, sha256 <64 hex>, from <CI artifact | local build>
NOVA-SDK commit:    <40 hex> (nova-conformance, OrbisLink)
OrbisLink commit:   <40 hex>
PC OS:              <name version>
Network:            private LAN, console 192.0.2.x, PC 192.0.2.x
Date:               <YYYY-MM-DD>
```

| ID | Result (Pass / Fail / Blocked / Not run) | Notes |
|---|---|---|
| L1 load | | |
| L2 banner and log lines | | |
| L3 start-up errors (if any) | | |
| L4 loopback only by default | | |
| L5 files only in /data/nova | | |
| L6 nova.log | | |
| N1–N3 LAN on | | |
| N4 reachable from the PC | | |
| N5 LAN off again | | |
| Conformance, no `--limits` | | passed / failed / skipped, skipped ids |
| Conformance, `--limits` | | passed / failed / skipped, skipped ids |
| A1 services | | |
| A2 pairing | | |
| A3 pairing errors | | |
| A4 status and manifest | | |
| A5 events | | |
| A6 log, code never in nova.log or klog | | |
| A7 revoke | | |
| A8 rest mode and wake | | |
| A9 activator services beside NOVA | | |
| A10 second copy refused | | same settings / `lan_enabled` changed |
| A11 pairing without the loader's connection, code on the TV only (draft 1.2) | | toast: home screen; log line |
| A12 session expiry (optional) | | |
| A14 files metadata (draft 1.2, `features.files`) | blocked: waits for the review | which usbN the port maps to |
| A15 klog relay not reachable (draft 1.2) | | |
| A16 console notices (draft 1.2, `features.notify`) | | toast shown: home screen / during a game; fourth in a minute refused |
| A17 approval by on-screen code (draft 1.2, `features.screen_approval`) | | |
| A18 discovery probe (draft 1.2, `features.discovery`) | | which `sysctl.*` keys are `ok` / `missing` |
| A19 free disk space (draft 1.2, `features.disk_space`) | | app / Settings, per disk; before and after the 1 GB file |
| A20 two apps on one NOVA (draft 1.2) | | second app's code on the TV: home screen / during a game; after a new send |
| A21 Remote Play registration (draft 1.2, `features.remote_play`) | | does `sceRemoteplayInitialize` answer; account id: right / none / not said; PIN refused after 130 s, app closed, NOVA stopped |
| Clean-up done | | |

## 9. Privacy when reporting

- Never share MAC addresses, PSIDs or other console IDs, account IDs or online
  IDs, serial numbers, real IP addresses, `devices.json`, device secrets,
  session keys or pairing codes, nor screenshots or photos that show any of
  them (settings and system information screens, user profiles).
- Use `192.0.2.x` for addresses in anything you share.
- NOVA masks secret-like values in its log, but logs client addresses and
  client names as they are. Before sharing terminal output or `nova.log`,
  replace the addresses and any client name that contains a personal name.
  A starting point, followed by reading it through:

  ```sh
  sed -E 's/([0-9]{1,3}\.){3}[0-9]{1,3}/192.0.2.x/g' nova.log > nova-redacted.log
  ```

## 10. Runs so far

### PS4, first run (partial)

```text
Console:            PS4
Firmware:           11.00
Activator:          nexHEN v1.05 (build 63)
Loader:             network ELF loader (nexHEN's elfldr), port 9021, output forwarded yes
NOVA-HEN commit:    d0f185ea38c3672b6e89ee11a4ece1f6832e7cde
ELF:                nova-hen-ps4.elf from the CI artifact, sha256 checked against its .sha256
Network:            private LAN, console 192.0.2.x, PC 192.0.2.x
```

| ID | Result | Notes |
|---|---|---|
| L1 load | Pass | |
| L2 banner and log lines | Pass | `ready on platform ps4 (unlisted)`, `listening on 127.0.0.1:7710`, banner; klog: `elfldr_spawn: pid N: ELF loaded and running` |
| L6 nova.log | Pass | Two lines; the banner is not in the file (expected, L6) |
| N1–N3 LAN on | Pass | LAN warning, `listening on <console address>:7710` |
| N4 reachable from the PC | Pass | Through A5 |
| A5 events | Pass | `nova-watch` (WSL build) paired with the code from the loader's output; `device.connected`, `session.started`, `session.ended` (same `session_id`), `device.disconnected`; `seq` 9, 10, 12, 13 (gaps expected) |
| A6 code never in nova.log | Pass (nova.log) | Only `pairing started` and `device paired`; klog not checked |
| Config not JSON | Pass (extra) | `config unreadable; restoring last-good copy`, started with the previous config |
| Second send, console not restarted | Seen | `previous run did not shut down cleanly: safe mode` (A10 output not recorded) |
| Clean-up | Done | |
| L3, L4, L5, N5, conformance, A1–A4, A7–A15 | Not run | A13 (toast) still to check |

An earlier attempt started a second ELF loader beside nexHEN's by mistake
(see 1.2): it failed with `Error spawning payload` and is not part of this
run.

### PS4, `.running` after a restart

Same console, firmware and activator as above. NOVA-HEN commit
`0b19a09a78547ae107ca9a5513a1b605b203e848`, `nova-hen-ps4.elf` from its CI
artifact (sha256
`c3054da87ca8374702b343ee7eaf85de226bf202a953858f6aae0f53121a171d`, checked against its `.sha256`).

| Check | Result | Notes |
|---|---|---|
| First send of this version after the older one | As documented | Safe mode: the older marker has no start time |
| Start after a real restart of the console | Pass | `info [recovery] previous run ended with a restart of the machine`, no safe mode |
| Crash within the same boot | Not run | Expected: safe mode |
| Console clock jump of more than 60 s within one boot | Not run | Expected: no safe mode (documented limit) |
| Rest mode | Not run | |

### PS4, run with `nova-watch.exe`

Same console, firmware and activator as above. NOVA-HEN commit
`f7aa9f9`, `nova-hen-ps4.elf` from its CI artifact (sha256
`fa6d2d44cf2e19ba6e3ae1a9236080cc05009bf8764d18815d9984343e48cee7`), and
`nova-watch.exe` from the CI artifact of `86aa1f4` (sha256
`090ea07c201dbaf19565ccdf6c425c0a8f4c70e3c008551c6becdf2370cb9113`), both
checked against their `.sha256`. Same ELF as in `86aa1f4`.

| Check | Result | Notes |
|---|---|---|
| Pairing with `nova-watch.exe` (Windows, store encrypted for the Windows account) | Pass | |
| A5 events | Pass | `device.connected`, `session.started` (`c6`), `session.ended` (`c6`), `device.disconnected`; `seq` 9, 10, 12, 13, as in the first run. The missing 11 was the `hello` of connection `c7`, the PC's greeting check (OrbisLink's `nova_probe`), opened while `c6` was logged in: expected, `seq` counts every event of the Bridge |
| Start after a real restart of the console | Pass | `previous run ended with a restart of the machine`, no safe mode |
| A13 pairing toast | Fail | Not shown in two rounds from the home screen; elfldr's own notification did show. Cause not known (A13). Shown in the next run (below) |
| `login failed` from the PC at start | Seen | Most likely an OrbisLink with NOVA support holding an older pairing (A6); not yet confirmed against the address in `nova.log` |
| A6 klog, N5, conformance, A1–A4, A7–A12, A14, A15 | Not run | |

### PS4, pairing toast with its outcome logged

Same console, firmware and activator as above (nexHEN v1.05, build 63,
firmware 11.00). NOVA-HEN commit `a79baaa`, `nova-hen-ps4.elf` from its CI
artifact (sha256
`aeb86faf2d3ba5952250144a5775f6c7690a335104e906b1bca1ba0cac7877a1`, the value
the CI job printed), and the same `nova-watch.exe` as above (sha256
`090ea07c201dbaf19565ccdf6c425c0a8f4c70e3c008551c6becdf2370cb9113`).

| Check | Result | Notes |
|---|---|---|
| A13 pairing toast, home screen | Pass | `NOVA pairing code: <code> (for 'nova-watch')` shown on the home screen, with the same code as the loader's output. `nova.log`: `pairing toast: request returned 0x00000000` |
| A13 notification list | Not kept | The toast was on screen only; it did not stay in the console's notification list (other nexHEN payloads' notifications do) |
| Pairing with `nova-watch.exe` | Pass | Credential stored encrypted for the Windows account |
| A13 during a game, A13 with a pairing left to expire | Not run | |

`a79baaa` sends the same request as the builds of the two earlier rounds (same
structure, same arguments); it only logs the call's status. The earlier rounds
are therefore not explained by a code change; what differed on the console
then was not recorded.

### PS4, free disk space and console notices from OrbisLink (partial)

The maintainer's PS4, with nexHEN v1.10 build 75 (the firmware was not written down for this run), NOVA `v0.1.0-dev.2` and OrbisLink
`v1.4.5-dev.173`. It counts for that console and those versions only. Conformance (section 4) was not run.

| Check | Result | Notes |
|---|---|---|
| Update from `v0.1.0-dev.1` to `v0.1.0-dev.2`, and a new pairing with `NOTIFY_CONSOLE` | Pass | |
| A16 console notices | Partial | The app's test notice was shown in the menu and during a game; `Transfer finished.` at the end of an upload; nothing with the app's switch off. Not run: `--limits` (the fourth in a minute), a pairing right after, `nova.log`'s lines, the feature turned off again |
| A19 (1) internal disk against Settings | Explained | 78.9 GB free. Settings > Storage said 255.5 of 390.4 GB before and after the file of step (3): it does not count the files in `/data`, so the two do not match and that is not an error. The calculation (`f_bavail`) stays |
| A19 (2) removable and absent disks | Pass | A 64 GB USB drive was listed with 58.6 GB in total and went away when it was taken out; the external disk that is not there: "not available" |
| A19 (3) the number follows a file | Partial | 74.5 GB after a 4.4 GB file was sent to `/data` (4.4 GB less). Not seen yet: the space coming back after the file is deleted |
| `Install finished.` | Not seen yet | |
