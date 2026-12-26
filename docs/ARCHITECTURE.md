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
| `IDisksProvider` | `statfs()` numbers for the disks of `storage.getSpace` (draft 1.2) |
| `IRemotePlayProvider` | the users signed in and the PIN of a Remote Play registration (draft 1.2, `remoteplay.*`) |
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

In the order of PROTOCOL.md §3.1:

1. transport: a message over 256 KiB closes with 1009, a binary frame with 1003,
   invalid UTF-8 with 1007,
2. limits: per-connection in-flight limit (64) and token bucket (20/s, burst
   40) -> `RATE_LIMITED`,
3. strict envelope decode (`nova::protocol::decode_request`: `id` 1..64
   characters in 0x21-0x7E, `deadline_ms` 1..3600000, `idempotency_key`
   1..128) -> `INVALID_REQUEST` / `UNSUPPORTED_VERSION`,
4. if logged in: `seq` strictly increasing and `mac` valid (otherwise
   `REPLAY_DETECTED` and close 1008 `replay`), then session expiry
   (`SESSION_EXPIRED`, not executed, close 1008 `expired`), then device not
   revoked (`UNAUTHENTICATED` and close 1008 `revoked`),
5. method lookup (`METHOD_NOT_FOUND`), pre-login whitelist (`UNAUTHENTICATED`),
6. auth methods are handled by the session layer (a second `auth.login` on a
   connection is `CONFLICT`); for the rest: capability not supported
   (`CAPABILITY_UNSUPPORTED`), then scope (`PERMISSION_DENIED`; revoking the
   session's own device needs no scope), then capability not available
   (`CAPABILITY_UNAVAILABLE`),
7. handler via `RpcDispatcher` (parameter validation -> `INVALID_REQUEST`),
8. deadline check after the handler (`DEADLINE_EXCEEDED`; side effects of the
   handler may already have happened).

## Threads

- transport: one accept thread, one thread per connection (bounded by
  `bridge.max_connections`, default 8, configurable 8..64; extra connections
  get HTTP 503 with `Retry-After: 1`; an upgrade request with an `Origin`
  header gets HTTP 403). Each connection thread calls `Bridge::tick` about
  twice a second: it ends an expired session and closes a connection idle for
  30 s before login (unless a pairing begun on it is pending). A handler that
  has to wait for a disk, and `auth.pair.begin` while the console's screen takes
  the code, leave `RpcContext::later`, and the same tick, then every 10 ms, sends
  the answer; the connection goes on with other requests;
- drives (`services/drive_reads.hpp`): `storage.getSpace` has at most one detached
  thread per disk, for the length of one `statfs()`, and `files.*` at most one per
  root, only while it has something to read there, the check every 5 s included.
  They hold only shared state, so one that never returns does not hold up the
  shutdown;
- `remoteplay.*` (`bridge/remote_play.hpp`): at most one detached thread, only while
  there are console calls to make, one after another, an invalidation included. An
  answer waits 3 s for its call; after that nothing else is tried until the call
  returns, and it holds up neither a connection nor the shutdown;
- the files poller, which starts that check and never touches a drive itself;
- one JobManager worker thread;
- event delivery runs on the publishing thread (job worker, connection thread or
  platform event source); connection writes are serialized per connection, and
  numbering plus sending of one event is serialized Bridge-wide, so `seq`
  increases on every connection whichever thread published.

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
.lock                    locked while a NOVA uses this directory (one at a time)
```

## Result shapes

Result shapes follow PROTOCOL.md Appendix B, which is normative:

- plain lists: `{"sessions": [...]}`, `{"plugins": [...]}`, `{"profiles": [...],
  "active_profile": id}`, `{"notifications": [...]}`, `{"jobs": [...]}` (every
  kept job, not paginated), `{"devices": [...]}` (revoked devices are not
  listed), `{"metrics": [...]}`, `{"capabilities": [...]}`;
- `profiles.apply` / `profiles.reset` -> `{"active_profile": id}`;
  `notifications.acknowledge` -> `{"id": id, "acknowledged": true}`;
- paginated: `games.getLibrary`, `diagnostics.getLogs` -> `{"items": [...],
  "next_cursor"?}` (cursor is opaque to clients; `limit` 1..200). Log levels
  are `debug|info|warn|error`; NOVA's `trace` lines are reported as `debug`;
- job-returning methods (`plugins.setEnabled`, `diagnostics.getReport`) return the
  job object of §7. A job's `result` (in `jobs.get`, `jobs.list` and `job.*`
  events) is included only for sessions holding the scope of the method that
  started it; `jobs.cancel` needs `MANAGE_JOBS` and that scope.

## Protocol interpretation choices

Decided with NOVA-SDK (checked by its `nova-conformance` tool):

- a pending pairing is bound to the connection that began it; an unknown,
  expired, cancelled or foreign `pairing_id` is answered `NOT_FOUND` and is not
  counted as a failed attempt;
- a wrong proof for a live pairing counts towards the same 5 failures per minute
  per address as failed logins;
- `auth.devices.revoke` answers `{"revoked": "<device_id>"}` first; then each
  of that device's connections, including the caller's own, gets an id-null
  `UNAUTHENTICATED` and is closed (1008 `revoked`). Revoking
  the session's own device needs no `ADMIN_OPERATIONS` (§4.2), so a client can
  unpair itself on a console that never grants that scope;
- `requested_scopes`: absent or empty requests the default grant; unknown names
  are ignored, so a list of only unknown names requests no scope (§4.1);
- at most one pending pairing: another `auth.pair.begin` gets `CONFLICT` with
  `details.retry_after_ms`, the pending one's remaining lifetime; closing the
  connection that began a pairing cancels it. `client_name` and every other
  string limit count Unicode code points; `client_name` loses control and bidi
  characters (`nova::protocol::display_safe`) before it is printed, logged or
  stored;
- session expiry: at the end of the lifetime events stop, the connection gets
  an id-null `SESSION_EXPIRED`, `session.ended` is published and the
  connection closes (1008 `expired`). A signed request read before that (the
  tick runs about twice a second) gets `SESSION_EXPIRED` with its own id, is
  not executed, and the same close follows. There is no re-login on that
  connection: it would reuse its `server_nonce`, hence the session key;
- close reasons with 1008 are exactly `replay`, `revoked`, `expired` and
  `idle`; shutdown closes with 1001;
- `events.subscribe` / `events.unsubscribe` take 1..32 patterns and answer
  `{"subscribed": [...]}`, the connection's patterns after the call;
  `events.unsubscribe` without `events` removes all. At most 64 patterns per
  connection: a subscribe that would pass that fails with `INVALID_REQUEST`
  and leaves the set unchanged (§8).

Where PROTOCOL.md is silent the NOVA Runtime chose:

- privileged scopes are confirmed on the console only after the pairing proof
  was verified, so unauthenticated peers cannot trigger approval prompts;
- `session.started` `{session_id, device_id}` is published at login, after
  `device.connected`. `session.ended` follows once per session: at expiry
  (after the `SESSION_EXPIRED` error), else when its connection closes (also
  after a revocation or a replay close). Both are published from the
  connection's own thread, so they never arrive in the wrong order;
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
