# Compatibility matrix

What each backend does, per capability. The capability manifest
(`system.getCapabilities`) is built from the same provider declarations, so a
client sees exactly this at run time.

Levels: **Tested** = automated tests passed on the host against the simulated
platform; **Build verified** = compiles and links for the console, never run;
**Unsupported** = the backend reports `Unsupported` / `CAPABILITY_UNSUPPORTED`.
No row is device verified.

## Targets

| Target | Detected when | Status |
|---|---|---|
| `host-simulated` | host build | Tested; all console data comes from JSON fixtures |
| `ps4-11.00` | PS4 build reports firmware 11.00 | Never reached yet: the PS4 backend cannot read the firmware version (below), so it reports `unlisted` |
| `ps5-11.00` | PS5 build reports firmware 11.00 | Same as PS4: reports `unlisted` |
| `unlisted` | any other platform or firmware | Capabilities still come from the provider declarations |

The two consoles are tracked separately. Nothing about PS5 is inferred from PS4.

## Protocol capabilities

| Capability (methods) | Host (simulated) | PS4 payload | PS5 payload |
|---|---|---|---|
| Transport, pairing, login, MAC, replay protection, rate limits | Tested | Build verified | Build verified |
| `system.info`, `system.status`, `system.capabilities`, `system.health` | Tested | Build verified; firmware and model `Unsupported`, OS release via `sysctl` | Build verified; firmware and model `Unsupported`, OS release via `uname()` |
| `sessions.*`, `notifications.*`, `jobs.*`, `profiles.*`, `diagnostics.*` (NOVA-owned) | Tested | Build verified | Build verified |
| `events.subscribe` / NOVA events (`job.*`, `device.*`, `plugin.*`, `system.*`, `update.completed`, `hello`) | Tested | Build verified | Build verified |
| `game.*`, `storage.changed`, `session.*` events | Tested where the fixture lists them | Unsupported | Unsupported |
| `games.active`, `games.library` | Tested | Unsupported | Unsupported |
| `plugins.read`, `plugins.manage` | Tested | Unsupported (plugin loading not implemented) | Unsupported (plugin loading not implemented) |
| `telemetry.metrics` | Tested; fixture metrics marked `estimated` | NOVA's own metrics only; provider metrics unsupported | NOVA's own metrics only; provider metrics unsupported |
| `auth.devices.*` (needs `ADMIN_OPERATIONS`) | Tested with a simulated approver | Never granted (no console approval prompt) | Never granted |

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
| `INotifier` | callback; approver optional | pairing code on the payload's stdout; privileged scopes refused | same |

"Unsupported" on a console means no function for it is declared in the
payload SDK's public headers, or NOVA-HEN has not implemented it yet. It is
never replaced by made-up data.

## Console runtime facts (not verified on hardware)

- Data directory `/data/nova`. NOVA-HEN does not read or write other homebrew
  environments' files.
- Port 7710, bound to `127.0.0.1` unless `bridge.lan_enabled` is `true` in
  `/data/nova/config.json`.
- The pairing code is written to standard output; payload loaders usually send
  it back to the connection that sent the payload. Not written to klog.
- Randomness comes from `/dev/urandom` (NOVA-SDK). If a payload cannot open it,
  pairing and login fail.
