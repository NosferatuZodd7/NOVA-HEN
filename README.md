<p align="center"><img src="docs/assets/logo.png" alt="NOVA-HEN" width="160"></p>

# NOVA-HEN

The console-side runtime of the NOVA ecosystem: a **NOVA Bridge** server (versioned JSON over WebSocket, contract in
[NOVA-SDK `docs/PROTOCOL.md`](https://github.com/NosferatuZodd7/NOVA-SDK/blob/claude/nova-ecosystem-master-plan-9dn2dn/docs/PROTOCOL.md))
and the services behind it — jobs, profiles, events, storage, telemetry, plugins, recovery — with PS4 and PS5 backends
kept separate behind one platform interface.

It does not exploit anything. It runs as homebrew on a console that is already jailbroken by other means, and
complements GoldHEN, etaHEN or nexHEN instead of replacing them.

## Status

| Part | State |
|---|---|
| Bridge: WebSocket transport, pairing, login, per-message MAC, replay protection, scopes, rate limits | Implemented, automated tests passed (host) |
| Services: jobs, profiles, events, storage, telemetry, plugin manager, recovery, game context, updates | Implemented, automated tests passed (host, simulated platform) |
| Integration with the NOVA-SDK client (pair, login, calls, events) | Automated test passed (host) |
| PS4 / PS5 platform backends and console builds | **Not done**: no console toolchain in this tree yet |
| Hardware | **Never run on a console** |

Everything platform-side is **simulated** in the host build (`source/platform/host`, fixtures in `fixtures/host`).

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

## Layout

```
include/nova_hen/   public headers: bridge, common, core, platform, services
source/bridge/      auth, capabilities, events, rpc, server, transport
source/common/      config, core, diagnostics, events, jobs, logging, profiles, compatibility
source/services/    game_context, plugin_manager, recovery, storage, telemetry, updates
source/platform/    host (simulated); ps4 and ps5 to come
tests/              unit, security, transport and NOVA-SDK integration tests
configs/            example config and profiles
fixtures/host/      fixture for the simulated host platform
```

## Docs

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — layers, interfaces, request pipeline, data directory
- [`docs/SECURITY_THREAT_MODEL.md`](docs/SECURITY_THREAT_MODEL.md) — assets, adversaries, no-TLS limitation, mitigations and tests
- [`CHANGELOG.md`](CHANGELOG.md), [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)

## Licence

GPL-3.0-or-later, see [`LICENSE`](LICENSE). Part of the NOVA ecosystem with
[OrbisLink](https://github.com/NosferatuZodd7/OrbisLink), [OrbisLinkTV](https://github.com/NosferatuZodd7/OrbisLinkTV)
and [NOVA-SDK](https://github.com/NosferatuZodd7/NOVA-SDK); see [`docs/ECOSYSTEM.md`](docs/ECOSYSTEM.md).
