# Compatibility matrix

What each backend does, per capability. The capability manifest
(`system.getCapabilities`) is built from the same provider declarations, so a
client sees exactly this at run time.

Levels: **Tested** = automated tests passed on the host against the simulated
platform; **Build verified** = compiles and links for the console; what was also
seen on one PS4 is said in its row, and does not change the word;
**Unsupported** = the backend reports `Unsupported` / `CAPABILITY_UNSUPPORTED`.
No row is device verified.

Hardware verification: partial runs on one PS4 (first with firmware 11.00 and nexHEN v1.05 build 63, its ELF loader on 9021;
last with nexHEN v1.10 build 75; [HARDWARE_TEST_PLAN.md, section 10](HARDWARE_TEST_PLAN.md#10-runs-so-far)).
Start-up, the log file, LAN binding, pairing, session events, free disk space and console notices were seen to
work there; with the published test version `v0.1.0-dev.2`: loading from the PC app through the jailbreak's ELF loader,
pairing, status, the free space of the internal disk, and a notice on the screen. Not seen yet: the notice
`Install finished.`, the free space after a file is deleted, and the pairing code on the screen for a NOVA that already
runs (new after `v0.1.0-dev.2`). No row changes level until the plan's section 6 is met (it needs a
conformance run, not done yet). Nothing has run on a PS5. A row becomes Device
verified for a console only through [HARDWARE_TEST_PLAN.md](HARDWARE_TEST_PLAN.md)
and its filled-in results.

## Targets

| Target | Detected when | Status |
|---|---|---|
| `host-simulated` | host build | Tested; all console data comes from JSON fixtures |
| `ps4-11.00` | PS4 build reports firmware 11.00 | Never reached yet: the PS4 backend cannot read the firmware version (below), so it reports `unlisted` |
| `ps5-11.00` | PS5 build reports firmware 11.00 | Same as PS4: reports `unlisted` |
| `unlisted` | any other platform or firmware | Capabilities still come from the provider declarations |

The two consoles are tracked separately. Nothing about PS5 is inferred from PS4.

## Minimum capability set for OrbisLink and OrbisLinkTV (v1)

What the apps need from a Bridge, and where the NOVA Runtime stands. Capability ids are
exactly the ids of the NOVA-SDK manifest (`system.getCapabilities`, also returned
by `auth.login`); "—" means the protocol has no capability id for it (it is part
of every v1 Bridge). Status words:

- **implemented (host-sim)**: implemented, automated tests and the NOVA-SDK
  conformance run pass against the simulated host platform;
- **build-only**: the console payload compiles and links with this code; not seen
  on a console, unless the cell says so;
- **not planned for v1**: no protocol v1 method exists, or no public SDK function
  to build it on.

| Need | Capability id | Host | PS4 | PS5 | Conformance checks |
|---|---|---|---|---|---|
| Find the Bridge (port 7710, `/nova/v1`) | `events.hello` | implemented (host-sim) | build-only | build-only | `transport.*`, `hello.*` |
| Console identity before pairing (`platform`, `bridge_version`, `protocol_version`) | `system.info` | implemented (host-sim) | build-only | build-only | `system.info_prelogin_reduced` |
| Pairing with the 6-digit code | — (`auth.pair.begin`, `auth.pair.complete`) | implemented (host-sim) | build-only, seen to work on one PS4 (`v0.1.0-dev.2`); code on the payload's stdout while that is the loader's connection, then also an on-screen toast; else on the screen only (draft 1.2 §10.7, **not tried on any console**) (toast on PS4: shown on the home screen in one run, not kept in the notification list; during a game not tested) | build-only; same as PS4 (toast not tested on PS5) | `pairing.*`, `limits.unknown_pairing_not_counted` |
| Login, per-message MAC | — (`auth.login`) | implemented (host-sim) | build-only | build-only | `login.*`, `mac.*`, `seq.*` |
| Capability manifest | `system.capabilities` | implemented (host-sim) | build-only | build-only | `capabilities.*` |
| Console identity after login (`firmware`, `provider`, `compatibility`) | `system.info` | implemented (host-sim) | build-only; `firmware` absent (Unsupported), target `unlisted` | build-only; same | `system.info_full` |
| Status panel: uptime, connections, LAN | `system.status` | implemented (host-sim) | build-only, seen on one PS4 (`v0.1.0-dev.2`) | build-only | this repository's tests |
| Health line | `system.health`, `diagnostics` | implemented (host-sim) | build-only | build-only | this repository's tests |
| Live updates | `events`, `events.system.warning`, `events.device.connected`, `events.device.disconnected` | implemented (host-sim) | build-only | build-only | `events.*` |
| Health changes | `events.system.health_changed`: reported unsupported, NOVA never sends it; apps poll `system.getHealth` (`system.health`, row above) | not implemented | not implemented | not implemented | this repository's tests |
| Progress of long operations | `jobs`, `events.job.started` … `events.job.cancelled` | implemented (host-sim) | build-only | build-only | `jobs.*` |
| Unpair this app (revoke its own device) | `auth.devices.revoke` of the session's own `device_id`, no scope needed | implemented (host-sim) | build-only | build-only | `auth.revoke_self` |
| Revoke another paired device from the app | `auth.devices` (`ADMIN_OPERATIONS`) | implemented (host-sim, simulated console approval) | build-only, never granted: no console approval prompt; reset all pairings instead ([SECURITY_THREAT_MODEL.md](SECURITY_THREAT_MODEL.md), L4) | same as PS4 | this repository's tests |
| Install a package | — | not planned for v1 | not planned for v1 | not planned for v1 | — |
| Rest mode / wake | — | not planned for v1 | not planned for v1 | not planned for v1 | — |

Install and rest mode: protocol v1 has no method for either, and the payload
SDKs declare no public function for them. The apps keep their current paths: the
installer of whichever activator the console runs (for example GoldHEN's,
etaHEN's or nexHEN's) for installs, and Remote Play for wake and rest mode. Remote
Play never depends on the Bridge, and the NOVA Runtime depends on no particular
activator.

Outside the minimum set (the apps may show them, but must not need them):
`games.active`, `games.library`, `plugins.read`, `plugins.manage`,
`telemetry.metrics`, `profiles`, `sessions`, `notifications`, and the
`events.game.*`, `events.plugin.*`, `events.session.*`,
`events.storage.changed`, `events.update.completed` events. On the consoles the
game, plugin and provider-telemetry ones are Unsupported (table below).

No hardware or user identifier of the console is exposed: an app
keys its pairing by its own console record (OrbisLink: host-id, else address).

## Maintainer's capability priorities, mapped to v1

In the agreed order. The left column uses the maintainer's names. These are not
SDK capability ids; the SDK ids and scopes (`READ_SYSTEM`, `READ_LIBRARY`,
`READ_TELEMETRY`, `READ_DIAGNOSTICS`, `MEDIA_STREAM`, `MEDIA_EXPORT`,
`MANAGE_PLUGINS`, `MANAGE_PROFILES`, `MANAGE_JOBS`, `ADMIN_OPERATIONS`) are
the ones NOVA-SDK defines. "No v1 method" means the protocol has nothing to
call, so no Bridge (host or console) can offer it.

Basis for the console column: the pinned payload SDKs (ps4-payload-sdk v0.9,
ps5-payload-sdk v0.50) declare no `sce*` function in their public headers. Their
console-specific headers are `klog.h` (write-only: `klog_printf`), `kernel.h`,
`mdbg.h` and (PS5) `iommu.h`, which the NOVA Runtime does not use (kernel and debugger
memory access), plus `authid.h`, `nid.h` and `payload.h`. Everything else is
FreeBSD libc / POSIX.

| # | Priority | SDK capability id (scope) | Host | PS4 | PS5 |
|---|---|---|---|---|---|
| 1 | install + queues | none: no v1 method | not planned for v1 | not planned for v1: no declared installer API in the SDK | not planned for v1: same |
| 2 | status.read | `system.info`, `system.status`, `system.health` (`READ_SYSTEM`); `diagnostics` (`READ_DIAGNOSTICS`) | implemented (host-sim) | build-only; firmware and model Unsupported | build-only; firmware and model Unsupported |
| 3 | events.read | `events` and `events.<name>` (`READ_SYSTEM`) | implemented (host-sim) | build-only for NOVA's own events (`job.*`, `device.*`, `plugin.*`, `system.*`, `update.completed`); `game.*` Unsupported | same as PS4 |
| 3a | "screen is Remote-Play-streamable" signal | none: no v1 event | not planned for v1 | not planned for v1: no declared API to learn it | not planned for v1: same |
| 4 | power.write (rest mode, wake, reboot) | none: no v1 method | not planned for v1 | not planned for v1; Remote Play keeps doing wake and rest mode | not planned for v1; same |
| 5 | log.read | NOVA's own log: `diagnostics` (`READ_DIAGNOSTICS`, `diagnostics.getLogs`) | implemented (host-sim) | build-only | build-only |
| 5a | log.read: klog | draft 1.2 `klog.read` (`READ_KERNEL_LOG`, privileged), not released | implemented (host-sim): relays a test service given with `--klog-port`; the scope only with `--approve-elevated` | build-only, **needs hardware test**: a TCP client of the activator's klog service on `127.0.0.1:3232`, never the kernel log device; unavailable while that service is off; each line redacted (v1) before it is kept, at most 2000 lines, reconnect every 5 s. Never reached today: `READ_KERNEL_LOG` is privileged and the payload approves no privileged scope | same as PS4 |
| 6 | saves.read / saves.write | none: no v1 method | not planned for v1 | not planned for v1: no declared save-data API; never key extraction or re-signing | not planned for v1: same |
| 7 | files.read / files.write (allowlist) | draft 1.2 `files.read` (`READ_FILES`, opt-in, in no default): `files.roots`, `files.list`, `files.stat`, metadata only; no file bytes and no write (design only: [CAPABILITY_FEASIBILITY.md](CAPABILITY_FEASIBILITY.md) §5.5) | implemented (host-sim): fixture roots over a sample tree | build-only, **needs hardware test**, **off** unless `features.files` is true in `config.json`: roots `usb0`..`usb7` (`/mnt/usbN`) with `free_bytes` (statfs), available only while a drive is mounted and answers; NOVA's data, `/dev`, `/proc`, `/sys`, `/kern` and the activators' folders hidden | same as PS4 |
| 8 | on-screen notifications | draft 1.2 `console.notify` (`NOTIFY_CONSOLE`, opt-in, in no default), not released; off unless config `features.notify` (`notifications.*` stay Bridge-to-client notices) | implemented (host-sim, `--notify`): `NOVA (<client>): <text>` printed as `SIMULATED SCREEN` | seen to work on one PS4 (`v0.1.0-dev.2`), its limits still **need a hardware test**, off by default: the same toast call as the pairing toast (per-function exception below) in a slot of its own, one at a time, at most 3 per device and 6 per console in 60 s; a text that looks private is refused, a client name that does is left out (`NOVA: <text>`). The pairing code is also shown as a toast | same as PS4 (no toast ever seen on a PS5) |
| 8a | approval of privileged scopes | draft 1.2 approval by on-screen code (PROTOCOL.md §10.4), not released; off unless config `features.screen_approval` | implemented (host-sim, `--screen-approval`) | build-only, **needs hardware test**, off by default: a pairing that requests `MANAGE_PLUGINS`, `ADMIN_OPERATIONS` or `READ_KERNEL_LOG` shows its code only as a toast, and entering it grants them. With the feature off nothing changes: privileged scopes are never granted on a console | same as PS4 |
| 8b | per-firmware evidence | draft 1.2 `discovery.probe` (`READ_DISCOVERY`, opt-in), not released; off on a console unless config `features.discovery` | implemented (host-sim): fixture sysctl values, the fixture's firmware, temperature and title, redacted v1 | build-only, **needs hardware test**, off by default: nine sysctl values read by MIB, redacted on the console before they leave; firmware, temperatures and title `missing` (no provider in this build) | same as PS4 |
| 8c | free disk space | draft 1.2 `storage.space` (`READ_TELEMETRY`, a default), not released; off unless config `features.disk_space` | implemented (host-sim, `--disk-space`): fixture `statfs()` answers | seen to work on one PS4 (`v0.1.0-dev.2`), the space coming back after a delete still **needs a hardware test**, off by default: `statfs()` of `/user`, `/mnt/ext0` and `/mnt/usb0..7`, counted only when a file system is mounted exactly there | the same calls, implemented separately, build-only (never run on a PS5), **needs hardware test**; the M.2 is not in the list |

Anything that becomes planned needs, first, a protocol method and scope in
NOVA-SDK and, for the consoles, a function declared in a public SDK header.

### Per-function exceptions to the header rule

The rule above stays. A function outside the public headers is used only as a
named exception, with written evidence, the maintainer's approval and a
hardware test before release. There is one:

**`sceKernelSendNotificationRequest` (on-screen toast of the pairing code, PS4 and PS5).**
Status: approved by the maintainer as a per-function exception. It is **not a
private kernel interface**: it is exported by the SDKs' system-library link
stubs, declared and called by the SDKs' own samples, and used by community
reference implementations. NOVA declares the prototype and request structure
the way the samples do, in the platform layer only
(`source/platform/ps4/ps4_platform.cpp`, `source/platform/ps5/ps5_platform.cpp`).
It was shown on one PS4 ([HARDWARE_TEST_PLAN.md, section 10](HARDWARE_TEST_PLAN.md#10-runs-so-far)); for the PS5 it has only
been compiled and linked and **needs a hardware test**.
Evidence (details in [CAPABILITY_FEASIBILITY.md](CAPABILITY_FEASIBILITY.md) §4.8;
`<stub>.so:<n> (idx)` is the index in `readelf --dyn-syms -W`):

- Stub export, ps4-payload-sdk v0.9: target/lib/libkernel.so:811 (idx) and
  libkernel_sys.so:74 (idx). The payload links it from libkernel_web.so:811 (idx).
- Stub export, ps5-payload-sdk v0.50: target/lib/libkernel.so:492 (idx) and
  libkernel_sys.so:491 (idx). The payload links it from libkernel_web.so:617 (idx).
- SDK sample, ps4-payload-sdk v0.9: samples/hello_world/main.c:21 (request
  structure: 45 reserved bytes, then a 3075-byte message), :27 (prototype),
  :37 (call).
- SDK sample, ps5-payload-sdk v0.50: samples/hello_world/main.c:21, :27, :37
  (the same); samples/notify_debug/main.c:27 (prototype). The rich
  `sceNotificationSend` (samples/notify/main.c:25, :84) is not used.
- Community reference, PS4: nexHEN @0b15de9: src/source/common/source/system.cpp:485
  (call, inside `notify` at :461).
- Community reference, PS5: ProsperoMgr @231363b: src/source/backend/src/notify.cpp:164
  (plain toast fallback) and :196 (bounded queue, because the call can block);
  nexHEN @0b15de9: src/source/common/source/system.cpp:553 (plain fallback).

For the pairing code it is used once per pairing a client began, off the Bridge
thread and only while that pairing is pending (not used, cancelled or expired),
at most one call in flight, no retry, at most 3 codes per address and 6 per
console in 60 s. A failure leaves only the standard-output path; when that is
closed (draft 1.2 §10.7), or for an approval (§10.4), the pairing fails. It reads and writes no device secret or credential store.

## Protocol capabilities

| Capability (methods) | Host (simulated) | PS4 payload | PS5 payload |
|---|---|---|---|
| Transport, pairing, login, MAC, replay protection, rate limits | Tested | Build verified | Build verified |
| `system.info`, `system.status`, `system.capabilities`, `system.health` | Tested | Build verified; firmware and model `Unsupported`, OS release via `sysctl` | Build verified; firmware and model `Unsupported`, OS release via `uname()` |
| `sessions.*`, `notifications.*`, `jobs.*`, `profiles.*`, `diagnostics.*` (NOVA-owned) | Tested | Build verified | Build verified |
| `events.subscribe` / NOVA events (`job.*`, `device.*`, `session.*`, `plugin.*`, `system.*`, `update.completed`, `hello`) | Tested | Build verified | Build verified |
| `game.*`, `storage.changed` events | Tested where the fixture lists them | Unsupported | Unsupported |
| `games.active`, `games.library` | Tested | Unsupported | Unsupported |
| `plugins.read`, `plugins.manage` | Tested | Unsupported (plugin loading not implemented) | Unsupported (plugin loading not implemented) |
| `telemetry.metrics` | Tested; fixture metrics marked `estimated` | NOVA's own metrics only; provider metrics unsupported | NOVA's own metrics only; provider metrics unsupported |
| `auth.devices.*` (needs `ADMIN_OPERATIONS`, except revoking the session's own device) | Tested with a simulated approver | Own device: build verified; others: never granted (no console approval prompt) | Same as PS4 |
| `files.read` (draft 1.2: `files.roots`, `files.list`, `files.stat`; `READ_FILES`) | Tested (fixture roots, sample tree, symbolic links, fixture `free_bytes`, a drive that stops answering) | Build verified only, **needs hardware test**, off unless `features.files` and **not to be turned on yet**: the 2 s limit for a stuck drive waits for the maintainer's review ([SECURITY_THREAT_MODEL.md](SECURITY_THREAT_MODEL.md), residual risks). USB roots `/mnt/usb0..7` | Same as PS4, **needs hardware test** |
| `console.notify` (draft 1.2; `NOTIFY_CONSOLE`; off unless `features.notify`) | Tested | Build verified; seen to work on one PS4 (`v0.1.0-dev.2`, in the menu and during a game); its limits and a conformance run still **need a hardware test** | Same as PS4, **needs hardware test** |
| `discovery.probe` (draft 1.2; `READ_DISCOVERY`; off on a console unless `features.discovery`) | Tested (fixture values, redaction, rate limit) | Build verified only, **needs hardware test** | Same as PS4, **needs hardware test** |
| `storage.space` (draft 1.2: `storage.getSpace`; `READ_TELEMETRY`; off unless `features.disk_space`) | Tested (fixture `statfs()` answers, absent and failing disks, a drive that never answers) | Build verified; seen to work on one PS4 (`v0.1.0-dev.2`: internal disk, USB drive, absent external disk); the space coming back after a delete and a conformance run still **need a hardware test** | Same as PS4, **needs hardware test** |
| Pairing on the screen while the loader's connection is closed (draft 1.2 §10.7; always on), so two apps can share one NOVA | Tested | Build verified only, not tried on any console, **needs hardware test** | Same as PS4, **needs hardware test** |
| Approval by on-screen code (draft 1.2; off unless `features.screen_approval`) | Tested | Build verified only, **needs hardware test** | Same as PS4, **needs hardware test** |
| `klog.read` (draft 1.2; `READ_KERNEL_LOG`, privileged; lines redacted v1) | Tested against a test service on 127.0.0.1 | Build verified only, **needs hardware test**; never granted today (no console approval prompt) | Same as PS4, **needs hardware test** |
| `events.files.roots_changed` (draft 1.2; also on a free-space move of 64 MiB) | Tested | Build verified only, **needs hardware test** | Same as PS4 |

## Platform interfaces

| Interface | Host | PS4 | PS5 |
|---|---|---|---|
| `IPlatformInfo` | fixture | id `ps4`; firmware/model `Unsupported`; OS release from `sysctl(kern.ostype, kern.osrelease)` | id `ps5`; firmware/model `Unsupported`; OS release from `uname()` |
| `IGameContextProvider` | fixture | `Unsupported` | `Unsupported` |
| `IProcessObserver` | fixture | read-only `sysctl(KERN_PROC_PROC)`, pid and name (not exposed by protocol v1) | same, implemented separately |
| `IPluginProvider` | fixture | `Unsupported` | `Unsupported` |
| `IStorageProvider` | fixture | NOVA data directory only; free space via `statfs` | same, implemented separately |
| `ICaptureProvider` | fixture | `Unsupported` | `Unsupported` |
| `ITelemetryProvider` | fixture (`estimated`) | `Unsupported` | `Unsupported` |
| `IUpdateProvider` | fixture | staging supported; activation `Unsupported` (restart the payload) | same |
| `IRecoveryProvider` | fixture | `Unsupported`; NOVA's own run marker is used | same |
| `IHenProvider` | fixture | NOVA itself (`nova`, not simulated) | same |
| `IEventSource` | fixture | no platform events | no platform events |
| `IFilesProvider` (draft 1.2) | fixture roots, `${FILES_DIR}` sample tree | roots `/mnt/usb0..7` (mount point); hides the activators' folders; POSIX only (`lstat`, `realpath`, `open` with `O_NOFOLLOW`, `opendir`/`readdir`/`dirfd`), needs hardware test | same, implemented separately |
| `IKlogProvider` (draft 1.2) | fixture port or `--klog-port` | port 3232 on 127.0.0.1 (`socket`, `connect`, `poll`, `recv`), needs hardware test | same, implemented separately |
| `IDisksProvider` (draft 1.2) | fixture `disks` | `statfs()` of the fixed places in `services/disk_space`, needs hardware test | same, implemented separately |
| `INotifier` | callback; approver optional; toast test double | pairing code on the payload's stdout, then a toast (exception above; seen on a PS4 home screen in one run); a toast only while that output is closed (not tried); privileged scopes refused | same (toast not tested on PS5) |

"Unsupported" on a console means no function for it is declared in the
payload SDK's public headers, or the NOVA Runtime has not implemented it yet. It is
never replaced by made-up data.

## Console runtime facts

Not verified on hardware unless marked "PS4 run": seen in the PS4 run above,
which is not Device verification.

- Data directory `/data/nova` (PS4 run: created, with `config.json`,
  `jobs.json`, `logs/`, `profiles/`, `recovery/` and `.running`; `.lock` came
  later and has not run on a console). The NOVA Runtime does not read or write the
  activator's or other payloads' files.
- Port 7710, bound to `127.0.0.1` unless `bridge.lan_enabled` is `true` in
  `/data/nova/config.json` (PS4 run: both).
- The pairing code is written to standard output; payload loaders usually send
  it back to the connection that sent the payload (PS4 run: nexHEN's ELF
  loader did, and pairing worked; the code was not in `nova.log`). Not written
  to klog (klog not checked yet). After
  that it is also shown as an on-screen toast while the pairing is pending
  (PS4 run: shown on the home screen and not kept in the notification list;
  whether it shows during games, and PS5, are not tested). While that connection
  is closed the toast is the only place that has it (not tried on any console).
- Randomness comes from `/dev/urandom` (NOVA-SDK). The Bridge probes it at
  start. If it cannot read it (then or later), the Bridge still runs but answers
  `auth.pair.begin`, `auth.pair.complete` and `auth.login` with
  `CAPABILITY_UNAVAILABLE` ("secure random source unavailable ..."), the `rng`
  health check reports `failing`, and the reason is logged (echoed to the payload's stderr). There
  is no fallback to weaker randomness. The SDK manifest has no capability id for
  the random source, and no client can log in to read a manifest while it is
  down, so the refusal itself is the report.
