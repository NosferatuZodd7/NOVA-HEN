<p align="center"><img src="docs/assets/logo.png" alt="NOVA Runtime logo" width="160"></p>

# NOVA Runtime

The NOVA services payload: the console-side runtime of the NOVA ecosystem, for a PS4 or PS5 that is already in
homebrew state. This repository keeps its original slug, `NOVA-HEN`, because pins, URLs and CI depend on it; "HEN" in
that name is legacy.

> **Status:** test versions only, published as pre-releases: `v0.1.0-dev.1`, `v0.1.0-dev.2`, and any later one that is
> on the [Releases](https://github.com/NosferatuZodd7/NOVA-HEN/releases) page. There is no stable version. Tested on the
> host with a simulated platform; seen to work in part on one PS4, never run on a PS5: nothing is Device verified yet,
> as [Status](#status) says.

**NOVA ecosystem:** [OrbisLink](https://github.com/NosferatuZodd7/OrbisLink) (desktop app),
[OrbisLink TV](https://github.com/NosferatuZodd7/OrbisLinkTV) (Android TV app),
[NOVA Runtime](https://github.com/NosferatuZodd7/NOVA-HEN) (console services payload, repository `NOVA-HEN`) and
[NOVA-SDK](https://github.com/NosferatuZodd7/NOVA-SDK) (Bridge protocol and client SDK).
How they fit together: [docs/ECOSYSTEM.md](docs/ECOSYSTEM.md).

## Status

| Mark | Means |
|---|---|
| ✅ | Verified on a real console (or needs none) |
| 🧪 | Built and covered by automated tests; not yet confirmed on a real console |
| 🚧 | In development |
| — | Does not apply |

| Part | Mark | State |
|---|---|---|
| Bridge: WebSocket transport, pairing, login, per-message MAC, replay protection, scopes, rate limits | 🧪 | Implemented, automated tests passed (host) |
| Services: jobs, profiles, events, storage, telemetry, plugin manager, recovery, game context, updates | 🧪 | Implemented, automated tests passed (host, simulated platform) |
| Integration with the NOVA-SDK client (pair, login, calls, events) | 🧪 | Automated test passed (host) |
| NOVA-SDK conformance checks (pinned SDK commit, see `NOVA_SDK_COMMIT`) | 🧪 | 0 failed (host); counts in [`docs/BASELINE_BUILDS.md`](docs/BASELINE_BUILDS.md) |
| Random source | 🧪 | Probed at start; without one, pairing and login are refused (fail closed) |
| PS4 / PS5 payloads (`nova-hen-ps4.elf`, `nova-hen-ps5.elf`), separate backends | 🧪 | Build verified (cross-built with ps4/ps5-payload-sdk); games, plugins, telemetry and capture report Unsupported |
| Hardware | 🚧 | PS4: partial runs on one console, below; no conformance run yet, so nothing is Device verified. PS5: **never run** |

Everything platform-side is **simulated** in the host build (`source/platform/host`, fixtures in `fixtures/host`).

### Hardware verification

Partial runs on one PS4, none on a PS5 ([results](docs/HARDWARE_TEST_PLAN.md#10-runs-so-far)).

- Seen there with `v0.1.0-dev.2`: loaded from the PC app through the jailbreak's ELF loader, paired, its status, the
  free space of the internal disk, and a notice on the screen.
- Not seen yet: the notice `Install finished.`, the free space after a file is deleted, the pairing code on the screen
  for a NOVA that already runs (new after `v0.1.0-dev.2`), and anything on a PS5.

[`docs/HARDWARE_TEST_PLAN.md`](docs/HARDWARE_TEST_PLAN.md) is the
step-by-step plan for a real console (loading, LAN binding, conformance from a PC, app checks, a results
template); a capability becomes Device verified only from its filled-in results.

## Features

A **NOVA Bridge** server (versioned JSON over WebSocket, contract in
[NOVA-SDK `docs/PROTOCOL.md`](https://github.com/NosferatuZodd7/NOVA-SDK/blob/claude/nova-ecosystem-master-plan-9dn2dn/docs/PROTOCOL.md))
and the services behind it — jobs, profiles, events, storage, telemetry, plugins, recovery — with PS4 and PS5 backends
kept separate behind one platform interface. It runs beside the activator's own services (FTP, installer, klog),
not instead of them.

What the apps get from it in v1: the console's status and health, live events, the progress of NOVA's own jobs and
NOVA's own (redacted) log, over an authenticated, paired connection (built and tested on the host; seen in part on one
PS4, not yet Device verified). Installing packages, files, saves, the kernel log, rest mode and on-screen notices are **not** in v1: for
those the apps keep using the activator's own services (installer, FTP, klog) and Remote Play
([`docs/COMPATIBILITY_MATRIX.md`](docs/COMPATIBILITY_MATRIX.md)).
[OrbisLink](https://github.com/NosferatuZodd7/OrbisLink) (desktop) talks to it through its NOVA console provider, and
[OrbisLink TV](https://github.com/NosferatuZodd7/OrbisLinkTV) through its NOVA client; in both, only in testing builds
and marked experimental.

## Requirements

- A PS4 or PS5 already in homebrew state, put there by any activator (GoldHEN, etaHEN, nexHEN or another), with its
  payload loader.
- To build: CMake and Ninja for the host build; [ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk) or
  [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) for the console payloads
  ([`docs/BASELINE_BUILDS.md`](docs/BASELINE_BUILDS.md) has the versions).

## Usage

Run a simulated Bridge on the host:

```sh
./build/nova-bridge-host --port 7710 --data-dir ./nova-data --verbose
```

It binds `127.0.0.1` unless `--lan` is given. Protocol v1 has no TLS: on a LAN, use it only on a trusted network.
The pairing code is printed on stdout, or with `--output-closed` on the simulated screen.

On a console: load `nova-hen-ps4.elf` or `nova-hen-ps5.elf` with the activator's payload loader (the file names keep
the legacy `nova-hen-` prefix); done on one PS4 so far, never on a PS5. It keeps its data in `/data/nova`, listens on port 7710 on
`127.0.0.1` unless `bridge.lan_enabled` is set in `/data/nova/config.json`, prints the pairing code on its
standard output only while that is the loader's connection (otherwise on the TV only, so that a second app can pair
with a NOVA that already runs; not tried on a console), then also shows it as
an on-screen toast while that pairing is pending (v1.1; seen on a PS4 home screen, not yet tested on PS5 or during a game), and never grants `MANAGE_PLUGINS` or `ADMIN_OPERATIONS` (there is no console approval prompt).

## Safety and privacy

- **The NOVA Runtime is not a homebrew enabler (HEN) or activator, and does not replace one.** It does not include
  one and does not exploit anything: no exploits, no signature or DRM bypass, no console keys.
- Protocol v1 has **no TLS**: requests are authenticated and replay-protected, not encrypted. Use the Bridge on a
  LAN only on a trusted network ([`docs/SECURITY_THREAT_MODEL.md`](docs/SECURITY_THREAT_MODEL.md)).
- No new capability is on by default; `MANAGE_PLUGINS` and `ADMIN_OPERATIONS` are never granted in v1.

## Building

Host build and tests:

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build
```

NOVA-SDK is taken from `../nova-sdk` when it is there (`-DNOVA_SDK_DIR=...` to point elsewhere), otherwise fetched
from GitHub. Options: `NOVA_HEN_WERROR`, `NOVA_HEN_BUILD_TESTS`, `NOVA_HEN_SDK_CLIENT`. Your build announces itself as
`<version>-local`; `NOVA_HEN_RELEASE` is for `release.yml` only.

Console payloads (build only):

```sh
cmake -S . -B build-ps5 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchains/ps5.cmake -DPS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
cmake --build build-ps5          # -> build-ps5/source/platform/ps5/nova-hen-ps5.elf
```

The same with `ps4` and `PS4_PAYLOAD_SDK`. SDK releases, versions and checksums are in
[`docs/BASELINE_BUILDS.md`](docs/BASELINE_BUILDS.md).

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

## Documentation

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md): layers, interfaces, request pipeline, data directory
- [`docs/SECURITY_THREAT_MODEL.md`](docs/SECURITY_THREAT_MODEL.md): assets, adversaries, no-TLS limitation, mitigations and tests
- [`docs/BASELINE_BUILDS.md`](docs/BASELINE_BUILDS.md): exact host and console build commands, toolchain versions, results
- [`docs/HARDWARE_TEST_PLAN.md`](docs/HARDWARE_TEST_PLAN.md): the PS4/PS5 hardware test plan and results template
- [`docs/releases/README.md`](docs/releases/README.md): test builds (tags `v<version>-dev.<N>`), how one is published and stopped
- [`docs/COMPATIBILITY_MATRIX.md`](docs/COMPATIBILITY_MATRIX.md): the minimum capability set for the apps, the maintainer's priorities mapped to v1, and what each backend supports
- [`CHANGELOG.md`](CHANGELOG.md), [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)

## License

GPL-3.0-or-later, see [`LICENSE`](LICENSE).

## Trademarks

"PlayStation", "PS4", "PS5", "DualShock", "DualSense" and "Remote Play" are trademarks of Sony Interactive
Entertainment. This project is not affiliated with or endorsed by Sony.
