<p align="center"><img src="docs/assets/logo.png" alt="NOVA Runtime" width="160"></p>

# NOVA Runtime

The NOVA services payload: the console-side runtime of the NOVA ecosystem. This repository keeps its original slug,
`NOVA-HEN`, because pins, URLs and CI depend on it; "HEN" in that name is legacy.

**The NOVA Runtime is not a homebrew enabler (HEN) or activator, and does not replace one.** It needs a console that
is already in homebrew state, put there by any activator (GoldHEN, etaHEN, nexHEN or another). It does not require a
particular activator, does not include one, and does not exploit anything.

What it contains: a **NOVA Bridge** server (versioned JSON over WebSocket, contract in
[NOVA-SDK `docs/PROTOCOL.md`](https://github.com/NosferatuZodd7/NOVA-SDK/blob/claude/nova-ecosystem-master-plan-9dn2dn/docs/PROTOCOL.md))
and the services behind it — jobs, profiles, events, storage, telemetry, plugins, recovery — with PS4 and PS5 backends
kept separate behind one platform interface. It runs beside the activator's own services (FTP, installer, klog),
not instead of them.

What the apps get from it in v1: the console's status and health, live events, the progress of NOVA's own jobs and
NOVA's own (redacted) log, over an authenticated, paired connection (built and tested on the host; one partial PS4 run,
not yet Device verified). Installing packages, files, saves, the kernel log, rest mode and on-screen notices are **not** in v1: for
those the apps keep using the activator's own services (installer, FTP, klog) and Remote Play
([`docs/COMPATIBILITY_MATRIX.md`](docs/COMPATIBILITY_MATRIX.md)).
[OrbisLink](https://github.com/NosferatuZodd7/OrbisLink) (desktop) talks to it through its NOVA console provider (in
builds with `ORBISLINK_WITH_NOVA`, off by default); [OrbisLinkTV](https://github.com/NosferatuZodd7/OrbisLinkTV)
(Android TV) has a NOVA client that the app does not use yet.

## Status

| Part | State |
|---|---|
| Bridge: WebSocket transport, pairing, login, per-message MAC, replay protection, scopes, rate limits | Implemented, automated tests passed (host) |
| Services: jobs, profiles, events, storage, telemetry, plugin manager, recovery, game context, updates | Implemented, automated tests passed (host, simulated platform) |
| Integration with the NOVA-SDK client (pair, login, calls, events) | Automated test passed (host) |
| NOVA-SDK conformance checks (pinned SDK commit, see `NOVA_SDK_COMMIT`) | 0 failed (host); counts in [`docs/BASELINE_BUILDS.md`](docs/BASELINE_BUILDS.md) |
| Random source | Probed at start; without one, pairing and login are refused (fail closed) |
| PS4 / PS5 payloads (`nova-hen-ps4.elf`, `nova-hen-ps5.elf`), separate backends | Build verified (cross-built with ps4/ps5-payload-sdk); games, plugins, telemetry and capture report Unsupported |
| Hardware | PS4: one partial run (firmware 11.00, nexHEN v1.05): start-up, log, LAN binding, pairing and events seen to work; no conformance run yet, so nothing is Device verified ([`docs/HARDWARE_TEST_PLAN.md`](docs/HARDWARE_TEST_PLAN.md#10-runs-so-far)). PS5: **never run** |

Everything platform-side is **simulated** in the host build (`source/platform/host`, fixtures in `fixtures/host`).

## Hardware verification

One partial run on a PS4, none on a PS5 (results in the plan's section 10). [`docs/HARDWARE_TEST_PLAN.md`](docs/HARDWARE_TEST_PLAN.md) is the
step-by-step plan for a real console (loading, LAN binding, conformance from a PC, app checks, a results
template); a capability becomes Device verified only from its filled-in results.

## Build and test (host)

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
```

NOVA-SDK is taken from `../nova-sdk` when it is there (`-DNOVA_SDK_DIR=...` to point elsewhere), otherwise fetched
from GitHub. Options: `NOVA_HEN_WERROR`, `NOVA_HEN_BUILD_TESTS`, `NOVA_HEN_SDK_CLIENT`.

Run a simulated Bridge:

```sh
./build/nova-bridge-host --port 7710 --data-dir ./nova-data --verbose
```

It binds `127.0.0.1` unless `--lan` is given. Protocol v1 has no TLS: on a LAN, use it only on a trusted network.
The pairing code is printed on stdout.

## Console payloads (build only)

```sh
cmake -S . -B build-ps5 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchains/ps5.cmake -DPS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
cmake --build build-ps5          # -> build-ps5/source/platform/ps5/nova-hen-ps5.elf
```

The same with `ps4` and `PS4_PAYLOAD_SDK`. SDK releases, versions and checksums are in
[`docs/BASELINE_BUILDS.md`](docs/BASELINE_BUILDS.md). The payload is meant for a console already in homebrew state
(any activator); one partial run on a PS4 so far, none on a PS5. The file names keep the legacy `nova-hen-` prefix. It keeps its data in `/data/nova`, listens on port 7710 on
`127.0.0.1` unless `bridge.lan_enabled` is set in `/data/nova/config.json`, prints the pairing code on its
standard output only while that is the loader's connection (otherwise pairing is refused), then also shows it as
an on-screen toast while that pairing is pending (v1.1; seen on a PS4 home screen, not yet tested on PS5 or during a game), and never grants `MANAGE_PLUGINS` or `ADMIN_OPERATIONS` (there is no console approval prompt).

## Layout

```
include/nova_hen/   public headers: bridge, common, core, platform, services
source/bridge/      auth, capabilities, events, rpc, server, transport
source/common/      config, core, diagnostics, events, jobs, logging, profiles, compatibility
source/services/    game_context, plugin_manager, recovery, storage, telemetry, updates
source/platform/    host (simulated), ps4, ps5 (payload backends, kept separate)
cmake/toolchains/   ps4.cmake, ps5.cmake (payload SDK build profiles)
tools/nova-watch/   host tool: prints a Bridge's events as JSON lines (hardware test plan)
tests/              unit, security, transport and NOVA-SDK integration tests
configs/            example config and profiles
fixtures/host/      fixture for the simulated host platform
```

## Docs

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — layers, interfaces, request pipeline, data directory
- [`docs/SECURITY_THREAT_MODEL.md`](docs/SECURITY_THREAT_MODEL.md) — assets, adversaries, no-TLS limitation, mitigations and tests
- [`docs/BASELINE_BUILDS.md`](docs/BASELINE_BUILDS.md) — exact host and console build commands, toolchain versions, results
- [`docs/HARDWARE_TEST_PLAN.md`](docs/HARDWARE_TEST_PLAN.md) — the PS4/PS5 hardware test plan and results template
- [`docs/COMPATIBILITY_MATRIX.md`](docs/COMPATIBILITY_MATRIX.md) — the minimum capability set for the apps, the maintainer's priorities mapped to v1, and what each backend supports
- [`CHANGELOG.md`](CHANGELOG.md), [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)

## Licence

GPL-3.0-or-later, see [`LICENSE`](LICENSE). Part of the NOVA ecosystem with
[OrbisLink](https://github.com/NosferatuZodd7/OrbisLink), [OrbisLinkTV](https://github.com/NosferatuZodd7/OrbisLinkTV)
and [NOVA-SDK](https://github.com/NosferatuZodd7/NOVA-SDK); see [`docs/ECOSYSTEM.md`](docs/ECOSYSTEM.md).
