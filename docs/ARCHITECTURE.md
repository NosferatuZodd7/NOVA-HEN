# NOVA Runtime architecture

The NOVA Runtime (repository `NOVA-HEN`, a legacy name) is the console-side
runtime of the NOVA ecosystem. It is not a homebrew enabler or activator and does
not replace one. It runs as an ordinary payload on a console that is **already**
in homebrew state, put there by any activator (GoldHEN, etaHEN, nexHEN or
another); it depends on none of them and includes none. It does not contain or
need exploits, kernel patches, privilege escalation, DRM or licence bypass, or
keys of any kind.

## Layers

```
            clients (NOVA-SDK, OrbisLink, OrbisLinkTV)
                          |  WebSocket, JSON, PROTOCOL.md v1.0
+---------------------------------------------------------------+
| bridge/transport  BridgeServer: POSIX TCP + RFC 6455 framing   |  (codec from nova::protocol)
+---------------------------------------------------------------+
| bridge/server     Bridge: sessions, hello, login state,        |
|                   seq/mac check, rate limits, scope and        |
|                   capability gating, event fan-out             |
| bridge/auth       AuthManager (pairing, devices, login),       |
|                   PermissionManager (scopes)                   |
| bridge/capabilities CapabilityRegistry (from provider support) |
| bridge/rpc        RpcDispatcher + method handlers              |
| bridge/events     EventBroker (seq, event_id)                  |
+---------------------------------------------------------------+
| services          plugin_manager, telemetry, game_context,     |
|                   storage, recovery, updates                   |
| common            config, logging, events (bus), jobs,         |
|                   profiles, diagnostics, compatibility, fs     |
+---------------------------------------------------------------+
| platform/interfaces  IPlatformInfo, IGameContextProvider, ...  |
+------------------+--------------------+-----------------------+
| platform/host    | platform/ps4       | platform/ps5          |
| SIMULATED,       | console backend    | console backend       |
| JSON fixtures    | (ps4-payload-sdk)  | (ps5-payload-sdk)     |
+------------------+--------------------+-----------------------+
```

Rules that hold across the tree:

- `source/common`, `source/services`, `source/bridge` and `source/main/runtime.cpp`
  never include Orbis/Prospero headers. Only `source/platform/ps4` and
  `source/platform/ps5` may, and they never share code with each other: PS5
  behaviour is never inferred from PS4.
- Every provider call returns `Outcome<T>` with one of `Ok`, `Unsupported`,
  `Unavailable`, `PermissionDenied`, `BackendError`. There are no bare bools and no
  fake successes. The RPC layer maps them to `CAPABILITY_UNSUPPORTED`,
  `CAPABILITY_UNAVAILABLE`, `PERMISSION_DENIED`, `BACKEND_ERROR`.
- Each provider declares `ProviderSupport {supported, available, limitations}`.
  The capability manifest is built only from those declarations, never from the
  platform name.
- Envelopes, error codes, scopes, method table, JSON codec, SHA-256/HMAC, nonce
  and MAC helpers and the WebSocket codec come from NOVA-SDK's `nova::protocol`
  library. The NOVA Runtime does not reimplement them.

## Platform interfaces (`include/nova_hen/platform/interfaces.hpp`)

| Interface | Purpose |
|---|---|
| `IPlatformInfo` | platform id (`host`/`ps4`/`ps5`), firmware, model, OS release |
| `IGameContextProvider` | active title, library (read-only) |
| `IProcessObserver` | read-only process metadata (pid, name, title id) |
| `IPluginProvider` | plugin discovery and load result (no isolation claimed) |
| `IStorageProvider` | allow-listed storage roots and free space |
| `ICaptureProvider` | screenshot capture |
| `ITelemetryProvider` | metrics with quality measured/estimated/unavailable |
| `IUpdateProvider` | running version, request activation of a staged update |
| `IRecoveryProvider` | whether the previous shutdown was clean |
| `IHenProvider` | who provides the capabilities (legacy name). The console backends report the NOVA Runtime itself: public SDK headers offer no way to identify the activator |
| `IEventSource` | platform events (`game.started`, ...) |
| `INotifier` | console UI: pairing code, approval of privileged scopes |

`Platform` bundles one instance of each. `Runtime` (`source/main/runtime.cpp`)
wires the services, the Bridge and the transport on top of any `Platform`.

## Request pipeline (`Bridge::on_text`)

1. size limit (256 KiB; the transport closes with 1009 before this point),
2. strict envelope decode (`nova::protocol::decode_request`),
3. per-connection in-flight limit (64) and token bucket (20/s, burst 40),
4. if logged in: `seq` strictly increasing and `mac` valid (otherwise
   `REPLAY_DETECTED` and close 1008), then session expiry (`SESSION_EXPIRED`,
   not executed; the next message closes 1008), then device not revoked
   (`UNAUTHENTICATED` and close 1008),
5. method lookup (`METHOD_NOT_FOUND`), pre-login whitelist (`UNAUTHENTICATED`),
6. auth methods are handled by the session layer; for the rest: scope check
   (`PERMISSION_DENIED`), capability check (`CAPABILITY_UNSUPPORTED` /
   `CAPABILITY_UNAVAILABLE`),
7. handler via `RpcDispatcher` (parameter validation -> `INVALID_REQUEST`),
8. deadline check after the handler (`DEADLINE_EXCEEDED`; side effects of the
   handler may already have happened).

## Threads

- transport: one accept thread, one thread per connection (bounded by
  `bridge.max_connections`, default 8; extra connections get HTTP 503);
- one JobManager worker thread;
- event delivery runs on the publishing thread (job worker, connection thread or
  platform event source); connection writes are serialized per connection.

## Data directory

All writes stay inside the NOVA data directory (host: `--data-dir`, console:
`/data/nova`). NOVA never touches the activator's or other payloads' files.

```
config.json              versioned config (schema 2), atomic writes
devices.json             paired devices incl. secrets, mode 0600
jobs.json                unfinished jobs (recoverable kinds are re-queued)
logs/nova.log[.1..N]     size-capped, rotated, redacted
profiles/*.json          NOVA-owned profiles; .active, .snapshot.json
plugins/state.json       enabled / quarantine state
recovery/*.last-good     last-known-good copies of NOVA config
diagnostics/report-*.json
updates/inbox|current|previous   update staging
.running                 unclean-shutdown marker
```

## Result shapes

PROTOCOL.md v1.0 does not fix every result shape and `protocol/schemas/` is still
empty, so the NOVA Runtime follows the NOVA-SDK client parser:

- plain lists: `{"sessions": [...]}`, `{"plugins": [...]}`, `{"profiles": [...],
  "active": id}`, `{"notifications": [...]}`, `{"jobs": [...], "next_cursor"?}`,
  `{"devices": [...]}`, `{"metrics": [...]}`, `{"capabilities": [...]}`;
- paginated: `games.getLibrary`, `diagnostics.getLogs` -> `{"items": [...],
  "next_cursor"?}` (cursor is opaque to clients; `limit` 1..200);
- job-returning methods (`plugins.setEnabled`, `diagnostics.getReport`) return the
  job object of §7.

## Protocol interpretation choices

Decided with NOVA-SDK (checked by its `nova-conformance` tool):

- a pending pairing is bound to the connection that began it; an unknown,
  expired, cancelled or foreign `pairing_id` is answered `NOT_FOUND` and is not
  counted as a failed attempt;
- a wrong proof for a live pairing counts towards the same 5 failures per minute
  per address as failed logins;
- `auth.devices.revoke` answers `{"revoked": "<device_id>"}` first, then closes
  that device's connections with 1008, including the caller's own;
- an expired session: the first correctly signed request gets `SESSION_EXPIRED`
  and is not executed, events stop, and the next message on that connection
  closes it (1008). There is no re-login on that connection: it would reuse its
  `server_nonce`, hence the session key;
- `events.subscribe` / `events.unsubscribe` take 1..32 patterns and answer
  `{"subscribed": [...]}`, the connection's patterns after the call;
  `events.unsubscribe` without `events` removes all.

Where PROTOCOL.md is silent the NOVA Runtime chose:

- privileged scopes are confirmed on the console only after the pairing proof
  was verified, so unauthenticated peers cannot trigger approval prompts;
- at most 64 subscription patterns per connection (`INVALID_REQUEST` above);
- `session.started` `{session_id, device_id}` is published at login, after
  `device.connected`. `session.ended` follows once per session: when a correctly
  signed request finds it expired (before the `SESSION_EXPIRED` answer), else
  when its connection closes (also after a revocation or a replay close). An
  idle expired session therefore ends when it next sends or disconnects; there
  is no timer. Both are published from the connection's own thread, so they
  never arrive in the wrong order;
- `sessions.list` lists only valid sessions (logged in, not expired, not
  revoked; the same test as event delivery), `session_id` as in the events,
  `started_at` the login time. Connections that have not logged in are not
  sessions;
- `device.disconnected` follows every `device.connected`, whatever closed the
  connection.

## Adding a platform backend

Implement the interfaces in `source/platform/<name>`, build a `Platform`, and call
`Runtime::create`. Declare `supported=false` for anything you cannot implement
with documented, public toolchain APIs. See `source/platform/ps4` and
`source/platform/ps5`.
