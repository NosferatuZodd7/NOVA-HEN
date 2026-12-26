# NOVA Runtime security threat model

Scope: the NOVA Bridge server and the NOVA services behind it, protocol v1.0.
Verification level of everything below: implemented and covered by automated
tests on the Linux host build with a simulated platform. Partial runs on one PS4
([HARDWARE_TEST_PLAN.md](HARDWARE_TEST_PLAN.md#10-runs-so-far)) do not verify the
defences below; nothing has run on a PS5.

## What the NOVA Runtime is not

The NOVA Runtime (repository `NOVA-HEN`) is not a homebrew enabler or activator.
It runs as an ordinary payload on a console already in homebrew state, by any
activator, and depends on none in particular. It contains no exploit, kernel patch, privilege escalation,
sandbox escape, DRM or licence bypass, key extraction, or arbitrary
memory/process manipulation, and the public API has no shell, memory,
process-control or arbitrary-path method. The console-side process therefore
has whatever rights the activator gives payloads; the NOVA Runtime does not try
to widen them.

## Assets

| Asset | Where | Why it matters |
|---|---|---|
| Device secrets | `devices.json` (0600) on the console; client secure storage | anyone with one can log in as that device |
| Session keys | memory only | integrity of a session's requests |
| Pairing code | the payload's standard output, only while that is the loader's connection to the PC that sent the payload (L3: in cleartext on the LAN), then a console toast while that pairing is pending (needs hardware test before release); while that connection is closed, the console's screen only (draft 1.2, below); never klog, `nova.log` or a protocol message; 120 s, single use | grants a new device |
| Scopes / privileged operations | device registry | plugin management, device revocation |
| NOVA config, profiles, plugin state | data directory | availability, exposure (LAN opt-in) |
| Logs and diagnostic reports | data directory, `diagnostics.*` | could leak secrets if not redacted |
| Console availability | — | a crash or hang affects the user's console session |

## Adversaries

1. **Passive LAN observer** (same Wi-Fi/LAN, LAN access enabled): reads all
   traffic.
2. **Active LAN attacker**: connects to the Bridge, sends arbitrary frames,
   replays or modifies traffic (MITM, ARP spoofing).
3. **Malicious or compromised paired client**: holds a valid device secret with
   some scopes.
4. **Malicious local homebrew / plugin** on the console: runs in the same
   environment, may read NOVA's data directory.
5. **Someone with the console or the loading PC in hand**: sees the pairing
   code in the loader's terminal on the PC or, once that is closed, on the TV
   (as do Remote Play viewers and a broadcast's audience); can reset all pairings through the
   activator's file access. There is no approval prompt on the consoles, so
   privileged scopes are never granted there, unless the draft 1.2
   `features.screen_approval` is turned on (below).
6. **Network file access**: an activator's FTP server or another LAN file
   service that can read `/data/nova` (L5).

Out of scope: attackers with kernel access on the console, attacks on the
activator (whichever one put the console in homebrew state), Remote Play traffic
(separate transport).

## No TLS in protocol v1 (accepted limitation)

The console runtime has no TLS stack NOVA can rely on, so protocol v1 provides
authentication, integrity and replay protection but **no confidentiality**:

- a passive observer of a **pairing** learns the device secret (it is returned in
  the clear) and can brute-force the 6-digit code from the proof offline;
- a passive observer of a **session** reads every request, response and event,
  but cannot forge requests without the session key;
- an active attacker present **during pairing** can take over the exchange.

Mitigations: the Bridge binds `127.0.0.1` unless LAN access is explicitly
enabled (`bridge.lan_enabled` or `--lan`), a warning is logged when it is, and
the docs say to pair only on a trusted network. TLS or an ECDH pairing exchange
is planned for protocol v1.1.

## Known limitations L3 to L5 (PROTOCOL.md 4.4)

**L3: the pairing code crosses the LAN.** The NOVA Runtime's local output
channel is the payload's standard output, which payload loaders forward to the
connection that sent the payload. The code therefore travels in cleartext from
the console to the loading PC; anyone who can observe that connection (the
passive observer above) can begin a pairing, read the code and complete it.
What the NOVA Runtime does, on the PS4 and PS5 builds:

- it prints the code only while its standard output is a connected socket (the
  loader's connection). If the loader gave standard output to klog, a console
  device, a pipe or a file, or the connection is gone, it prints nothing and
  shows a code on the TV only (draft 1.2, "Pairing on the screen" below). This
  also covers activators or
  autoload paths that forward a payload's standard output to klog, which is
  commonly readable from the LAN;
- the code is never logged: the `auth` log lines name the pairing id and the
  (cleaned) client name only, and log redaction masks `code` values as a
  second line of defence. Logs are echoed to standard error, which some loaders
  forward to klog: they never hold the code;
- the code is in no protocol message, diagnostic report or file;
- v1.1 (PS4: seen on the home screen in one run; PS5 and during games not
  tested): once printed, the code is also
  shown as an on-screen toast (`sceKernelSendNotificationRequest`, see
  COMPATIBILITY_MATRIX.md, per-function exceptions). It is sent once
  per pairing, off the Bridge thread, only while that pairing is pending; a
  blocked or failed call is dropped. Anyone who can see the screen, a broadcast
  or a Remote Play stream sees the code, and the toast may stay in the
  console's notification list after the pairing ended (PS4, one run: it did
  not; PS5 unverified; the code is single use and short-lived, so a stale one
  completes nothing).

What it cannot control: what the loader on the console does with that
connection (a loader that also copies payload output to klog or to its own log
would leak the code; none we know of does, unverified), what the PC does with
it (terminal scrollback, logs of the tool that sent the ELF), and whether
anyone still reads it: a connection that the PC has closed looks connected
until the console's next write is answered. NOVA therefore looks again after it
has written the code, for up to 200 ms; if the PC's system has said by then that
the connection is gone, that code is dropped and a new one goes to the TV.
Without an answer in that time the code counts as delivered, though it reached
nobody but an observer of the LAN. The look holds that connection's lock, and
event delivery takes the locks in turn: with a loader that has only finished
sending, a peer that begins and leaves in a loop delays events by up to 200 ms
each time. Requests are still answered.
Guidance: enable LAN access only on a trusted network, keep the loader
connection open only while pairing, and close it afterwards.

## Pairing on the screen while the output is closed (decision, draft 1.2)

**Decision.** When nobody reads the payload's output any more, NOVA no longer
refuses to pair: it shows the code on the console's screen only (NOVA-SDK
PROTOCOL.md §10.7). This is always on, with no switch in `config.json`. Reason:
two apps (a PC and a TV) are to use one running NOVA. Before, the second could
only pair after NOVA had been sent again with a loader connection kept open,
which also puts the code on the LAN (L3); on the screen it does not cross it.
It is reachable only where the Bridge is: on `127.0.0.1`, or on the LAN once
the user has set `bridge.lan_enabled`.

**What gets worse (accepted).** Closing the loader's connection used to close
pairing altogether. Now any peer that reaches port 7710 can start one at any
time while NOVA runs:

- *What it sees*: `pairing_id`, the lifetime and `code_shown_on: "screen"`,
  never the code. *What the user sees*: a toast with a code and the name that
  the peer chose.
- *Guessing*: 3 of 1 000 000 per code. The limits (3 codes per address and 6 per
  console in 60 s, 5 wrong proofs per address in 60 s) allow at most 5 guesses a
  minute from one address and 18 from four or more: about 0.7 % and 2.6 % for a
  whole day without a pause, with a toast on the TV every 10 s all that time.
  Success gives the default and opt-in scopes, never a privileged one.
- *Denial*: it can hold the one pending pairing, as before (L6), or use up the
  console's six codes, so that nobody else pairs. Paired apps are not affected.
- *A name that imitates something*: the toast always starts with
  `NOVA pairing code:` and has the name in quotes, without control and bidi
  characters, but a peer may call itself `OrbisLink TV`. The code is useless
  to it unless a person types it into the attacker's app or reads it out. A
  user enters only a code that their own app has just asked for.
- *Someone who sees the screen* (in the room, Remote Play, a broadcast) can
  read the code. To use it they also need the connection that began that
  pairing, so they have to be the peer that started it: a LAN peer who sees the
  screen can pair alone. The toast that repeats an output code already gave
  that; now it no longer needs the loader's connection.

Recovery is `bridge.lan_enabled: false`, and L4 for a device that got in. The
approval of privileged scopes is unchanged: `features.screen_approval`, asked
for by the client, and the code on the screen only.

**L4: revoking one other device is impossible on the consoles.** They never
grant `ADMIN_OPERATIONS` (no approval prompt), and the NOVA Runtime has no
local revoke. A device can revoke itself (`auth.devices.revoke` with its own
`device_id`); a lost phone or TV box cannot be revoked that way. Recovery is to
reset all pairings:

1. Stop NOVA: use the activator's function that ends a payload if it has one,
   otherwise reboot the console (NOVA is not installed; it runs only when sent).
2. With the activator's file access (FTP or file manager), delete
   `/data/nova/devices.json`. Nothing else holds pairings.
3. Send the payload again. Every client must pair again; on each client, forget
   the old pairing (OrbisLink: **Forget the pairing**).

**L5: device secrets at rest.** `devices.json` holds every `device_secret` in
recoverable form, because the HMAC checks need it. It is written owner-only
(0600) inside `/data/nova`, but payloads run with broad rights and activators'
FTP servers typically serve the whole file system, so anything with file access
to the console can read it and then log in as every paired device. There is no
directory a default FTP server does not serve. Guidance: do not run an open FTP
(or other file) service while LAN access is enabled, and reset all pairings
(L4) after any exposure.

## Mitigations and their tests

| Threat | Mitigation | Test(s) |
|---|---|---|
| unauthenticated use of the API | pre-login whitelist: pairing, login, reduced `system.getInfo` | `security: unauthenticated_calls_are_rejected`, `bridge: hello_and_reduced_prelogin_info` |
| guessing the pairing code | 6 digits, 3 attempts then the pairing is cancelled, 120 s expiry, one pending pairing, bound to the connection that began it | `security: pairing_lockout_after_three_wrong_proofs`, `pairing_expires_after_120s_and_is_single_and_bound` |
| codes put on the TV by any peer (draft 1.2 §10.7) | at most 3 per address and 6 per console in 60 s, approvals by code and the toast of an output code included; monotonic clock, at most 6 entries kept, not reset by a new connection; over it `RATE_LIMITED` and no code is made (a toast is left out) | `security: codes_on_the_screen_are_limited_per_address_and_for_the_console`, `approvals_by_code_count_towards_the_limit` |
| a code on the screen that grants too much | only a code shown for §10.4 approves privileged scopes; one that is there because the output is closed approves none, and names none | `security: closed_output_puts_the_code_on_the_screen_only` |
| a code sent another way when the screen does not take it, or a console call that hangs | the pairing is dropped and answered `CAPABILITY_UNAVAILABLE` when the call fails, has not returned after 2 s or cannot start; the call has its own thread and the Bridge goes on | `security: a_code_the_screen_does_not_take_drops_the_pairing`, `closed_output_without_a_screen_refuses_to_pair` (console call: build verified only) |
| login brute force | HMAC proof over a fresh server nonce; 5 failed logins / wrong pairing proofs per minute per address (an unknown `pairing_id` is `NOT_FOUND` and not counted: no proof is checked for it) -> `RATE_LIMITED`; same error for unknown, revoked and wrong proof | `security: wrong_login_proof_and_unknown_device`, `failed_logins_are_rate_limited_per_address`, `unknown_pairing_id_is_not_found_and_not_counted` |
| proof replay on another connection | proof depends on the per-connection `server_nonce` | `security: wrong_login_proof_and_unknown_device` |
| request replay / tampering | strictly increasing `seq`, HMAC `mac` with the session key, constant-time compare; failure -> `REPLAY_DETECTED` and close | `security: replay_repeated_seq_closes`, `replay_bad_or_missing_mac_closes` |
| stolen session after expiry | 1 h sessions; at expiry events stop, the connection gets an id-null `SESSION_EXPIRED`, `session.ended` is published and the connection closes (1008 `expired`), checked about twice a second; a signed request read in between gets `SESSION_EXPIRED` with its id and is not executed; no re-login on that connection (would reuse the session key); a bad signature is still `REPLAY_DETECTED` | `security: session_expires_after_one_hour`, `session_expiry_is_announced_without_a_request`, `expired_session_with_bad_signature_is_replay` |
| idle unauthenticated connections | closed (1008 `idle`) 30 s after opening without a login, except while a pairing begun on them is pending | `security: pre_login_idle_timeout_spares_a_pending_pairing`, `transport: transport_ticks_close_an_idle_connection` |
| web pages reaching the Bridge | an upgrade request with an `Origin` header (browsers always send one) is refused with HTTP 403 | `transport: binary_frame_and_bad_path_are_rejected` |
| hostile client names | `client_name` (1..64 code points) loses control and bidi characters before it is printed with the code, logged or stored | `bridge: client_name_counts_code_points_and_is_cleaned` |
| pairing code leaking to klog | printed only to a connected-socket standard output (L3 above); never logged | `services: pairing_code_channel_must_be_a_connected_socket`, `a_closed_loader_connection_is_seen_after_the_write` (console path: build verified only) |
| pairing code toast outliving its pairing, or a blocking toast stalling the Bridge | one toast per pairing, only while it is pending (not used, cancelled, expired or dropped with its connection); sent on a detached thread, at most one in flight, failures dropped | `security: pairing_toast_only_while_the_pairing_is_pending`, `pairing_toast_runs_off_the_caller_thread_one_at_a_time` (console call: build verified only, needs hardware test before release) |
| job results seen by the wrong session | a job's `result` (in `jobs.get`, `jobs.list`, `job.*` events) only for sessions with the scope of the method that started it; `jobs.cancel` needs that scope too | `bridge: job_results_need_the_starting_methods_scope` |
| lost or compromised client | revocation (`ADMIN_OPERATIONS`, or a session revoking its own device; on the consoles only the latter, see L4) sends each of the device's connections an id-null `UNAUTHENTICATED`, closes them (1008 `revoked`, after the revoke answer) and blocks login | `security: revoked_device_session_is_closed`, `bridge: admin_device_management_and_revocation`, `revoking_its_own_device_needs_no_admin` |
| no secure random source on a console (unverified whether a payload can read `/dev/urandom`) | RNG probed at start and on every failure; while it fails, pairing and login are refused with `CAPABILITY_UNAVAILABLE`, the `rng` health check is `failing`, the hello keeps a placeholder nonce that is never used; no weaker fallback | `security: no_random_source_at_startup_refuses_pairing_and_login`, `random_source_failing_later_disables_pairing_and_login` |
| over-privileged clients | default scopes per client kind; the grant is never more than requested (unknown scope names are ignored); `MANAGE_PLUGINS` / `ADMIN_OPERATIONS` only after console approval, asked only after a valid pairing proof | `security: scope_denial`, `elevated_scopes_need_console_approval`, `bridge: permission_defaults_and_elevation`, `unknown_scope_names_are_ignored_when_pairing` |
| malformed input | strict envelope decoding, parameter validation, JSON depth limit (NOVA-SDK) | `security: malformed_and_oversized_messages` |
| memory exhaustion | 256 KiB message limit (close 1009), 8 KiB handshake limit with 5 s timeout, 64 in flight, 8 connections by default (configurable 8..64; beyond it HTTP 503 with `Retry-After`), bounded job history, log ring and notification list | `security: malformed_and_oversized_messages`, `transport: oversized_frame_closes_1009`, `connection_limit_and_graceful_shutdown` |
| request floods | 20 req/s per connection, burst 40 | `security: request_rate_limit_per_connection` |
| secrets in logs or reports | redaction of secret-like keys and long hex runs at log time and again in reports; secrets never logged | `common: redaction_masks_secrets`, `bridge: device_registry_persists_and_is_private` |
| device secrets on disk read by other users | `devices.json` written 0600, atomic writes | `bridge: device_registry_persists_and_is_private` |
| profile used to widen exposure | profiles may only set `logging.level`, `plugins.autoload`, `telemetry.poll_interval_ms`; strict validation; snapshot/rollback | `profiles: profiles_cannot_touch_security_or_bridge`, `rollback_when_hook_fails` |
| path traversal | storage only through allow-listed roots; update packages and manifests reject absolute paths and `..` | `services: storage_only_allow_listed_roots`, `update_rejects_path_escape_and_bad_manifest` |
| reading outside a files root (draft 1.2, `files.*`) | lexical path check (`..`, `.`, absolute, empty segments, backslash, unsafe characters -> `INVALID_REQUEST`); then every component `lstat()`ed, a symbolic link never followed (only shown as `symlink`), the result equal to its `realpath()`, the listed directory opened with `O_NOFOLLOW` and compared (device, inode) with what was checked; NOVA's data directory, `/dev`, `/proc`, `/sys`, `/kern` and the activators' folders hidden (`NOT_FOUND`, left out of listings); roots that are links or (USB) not a mounted file system are unavailable; metadata only, no file bytes | `files_klog: files_path_escapes_and_links`, `files_never_show_nova_data_or_kernel_trees`, `files_root_states` (console roots: build verified only, needs hardware test) |
| a drive that stops answering (draft 1.2, `files.*`) | every call on a drive on that drive's own thread, one at a time, holding only shared state; about 2 s per request, then `CAPABILITY_UNAVAILABLE`; the root is not available once the 5 s check, which goes ahead of the requests that wait, gets no answer either; requests nobody waits for any more are dropped | `stuck_drive`: each call that can hang, two drives, a busy drive, a drive that comes back, stopping meanwhile, expired requests, the whole Bridge with two clients (console drives: build verified only, needs hardware test) |
| over-broad file or kernel-log access (draft 1.2) | `READ_FILES` is opt-in (in no default, granted only when requested); `READ_KERNEL_LOG` is privileged, so never granted on a console today; the klog relay is a client of the activator's service on 127.0.0.1 only, starts only on the first authorized `klog.read`, keeps a bounded ring (2000 lines, 512 bytes each) and cleans every line (UTF-8 repaired, control and bidi characters removed) | `files_klog: files_check_order_and_scopes`, `klog_ring_overflow_and_cursors`, `klog_service_absent`, `klog_through_the_bridge` |
| misuse of the Remote Play registration (draft 1.2, `remoteplay.*`) | off unless `features.remote_play`; `PAIR_REMOTE_PLAY` is privileged, so on a console only a pairing approved on the TV (`features.screen_approval`) has it; one PIN on the console, 120 s at most, of the device and session that asked, invalidated when any of them ends; a notice with the app's name before each PIN, without which none is made; 3 per device and 6 per console in 60 s; the PIN and the account ids in no log, event, job, report, error or notice; console calls off the connections' threads, one at a time, with a time limit | `remote_play`: scope, one PIN, limits, no notice no PIN, session/expiry/revoke/stop, calls that hang, `neither_pin_nor_account_is_anywhere_else` (consoles: build verified only, needs hardware test) |
| tampered update package | SHA-256 of every staged copy checked against the manifest before an atomic rename; previous version kept | `services: update_verify_failure_leaves_current_untouched`, `update_stage_verify_and_keep_previous` |
| a second copy of NOVA on the same data (sent again with another port or address in the config) overwriting `devices.json` | an exclusive lock on `.lock` in the data directory, taken before anything is read or written; the second copy ends at once. A NOVA from before this lock does not hold it | `services: second_copy_on_the_same_data_leaves_everything_alone` (console: build verified only) |
| crash-looping plugin | consecutive-failure count, quarantine after 3, safe mode after an unclean shutdown | `services: plugin_quarantine_after_repeated_failures`, `recovery_detects_unclean_shutdown_and_restores_config` |
| fake capabilities | manifest built from provider declarations; unsupported -> `CAPABILITY_UNSUPPORTED` | `bridge: capabilities_come_from_provider_declarations`, `services: host_outcomes_are_typed_never_fake` |

## Residual risks

- No confidentiality on the LAN (above), and the pairing code crosses it (L3).
- Device secrets are stored unencrypted in the data directory (L5). Another
  payload running with the same rights can read them. The console offers no
  per-application secure storage NOVA can rely on.
- One lost device cannot be revoked on its own on the consoles (L4).
- Plugins are not isolated from the NOVA process; quarantine only stops loading
  a plugin that keeps failing.
- The deadline check runs after a handler: a request answered with
  `DEADLINE_EXCEEDED` may still have had its effect.
- A message has 5 s in all to go out (0.5 s while NOVA stops); one that does not
  ends its connection. Until then a logged-in client that subscribes and does not
  read can hold up the threads that publish an event (job worker, other
  connections' logins and closes), because events are numbered and sent in order
  Bridge-wide. A client that needs more than 5 s to read one message (256 KiB at
  most) cannot use NOVA. The 5 s are per message, not per connection: a paired
  device that takes a little less than that over every event is not cut before
  its session ends (1 h), can log in again, and the events of all the others
  wait for it. Only the end of its pairing stops it: on the consoles, by that
  device itself or by a reset of all the pairings (L4).
- The pairing code is only as private as the loader's connection and the
  loading PC (L3), and, with the toast, the console screen and anything that
  mirrors it.
- Any peer that reaches the Bridge can start a pairing whose code appears on
  the TV, whenever NOVA runs ("Pairing on the screen" above). The limits are on
  codes, not on patience: guessing for days is noisy, not impossible. A TV that
  shows no toast (notifications off, during a game) makes pairing fail for the
  user, not for an attacker who only guesses.
- Draft 1.2 files, a USB drive that stops answering: `lstat()`, `realpath()`,
  `open()`, `opendir()`, `readdir()` and `statfs()` on it cannot be interrupted.
  Every one runs on a thread of its drive, at most one per drive, by the
  mechanism of `storage.getSpace` (`services/drive_reads.hpp`): a request is
  answered within about 2 s, and another drive, another client and the stop of
  NOVA do not wait. The drive's root becomes `available: false` when the check
  that runs every 5 s gets no answer either (up to about 7 s later), until a
  check is answered; before that each request to it waits its own 2 s. The check
  goes ahead of the requests that wait, so many requests do not make a drive that
  answers unavailable; only the read in progress delays it, so one read of over
  2 s may. What is left: the stuck thread itself stays until the call returns,
  two for a drive that `storage.getSpace` is asked about too; whether a console can end the NOVA process while a call is stuck in
  its kernel is not known (only a hardware test can tell); and a drive that is
  only slow looks like a stuck one, so a folder that takes over 2 s to list is
  never listed; and a root is a port, not a drive, so a new drive put in the
  port of the stuck one is refused too, until the stuck call returns or NOVA
  starts again. The folders that are never shown (NOVA's data directory, the
  activators' folders) are resolved once at start, with no limit: they are on
  the console's own disk, but if one were a link to a stuck USB drive, NOVA
  would not start. Host tests only (`stuck_drive`). **`features.files` stays off
  everywhere, waiting for the maintainer's review**, and then for a hardware test.
- The free space of NOVA's own data directory (health check) is read the same
  way: a disk that does not answer costs each `system.getHealth`,
  `diagnostics.getHealth` and diagnostics report about 2 s on the thread that
  asks, and the check then says `degraded`. NOVA's own files on that disk
  (`config.json`, `devices.json`, the log) are read and written with no limit:
  with the console's own disk stuck, NOVA does not work, and neither does the
  console.
- Draft 1.2 files: a check-then-use race remains between the per-component
  `lstat()` checks and `lstat()`/`opendir()` of the final entry. A local
  process that swaps a directory for a link in that window could at most make
  NOVA list or stat one directory it just checked was inside the root; the
  `O_NOFOLLOW` open plus device/inode comparison closes the listing case, not
  the `files.stat` case (metadata of one entry). Remote clients cannot create
  links: there is no write method.
- Draft 1.2 klog: kernel-log lines can contain addresses and other system
  details. This is why the scope is privileged; it must not be made grantable
  on a console without an approval route (CAPABILITY_FEASIBILITY.md §5.4 (a)).
- Draft 1.2 approval by on-screen code (`features.screen_approval`, off by
  default, not hardware tested): the route above. A pairing that asks for a
  privileged scope shows its code only on the TV, so reading the loader's
  output is no longer enough; but anyone who sees the TV (in the room, Remote
  Play viewers, a broadcast) can read it while it is pending, and a toast that
  does not show makes approval fail closed. Turn it on only for the test or
  when that trade-off is accepted.
- Draft 1.2 `console.notify` (`features.notify`, off by default): a client
  with `NOTIFY_CONSOLE` can put short text on the TV. It always starts with
  `NOVA (<client>):` or, without the name, `NOVA:`, is display-safe and at most
  120 code points, so it does not start like a system message or the pairing
  toast (`NOVA pairing code:`). It is data, never a format
  string. At most 3 notices per device and 6 for the console in 60 s, counted
  by the Bridge; reconnecting or pairing again does not reset that. A text
  that looks private (redaction v1 would change it, or six digits alone) is
  refused; that is a floor (it knows no names of people or games). A client
  name that does not pass the same check is left out, and the notice is shown.
  Accepted: a client can so choose a name that hides which device sent the
  notice (the log has its device id), and, as before, a name with `)` or `:`
  can imitate the end of the prefix. Such characters are kept because ordinary
  names have them ("Living room (TV)"), the user saw that name when pairing,
  and the text after the prefix could say the same thing anyway. Neither
  errors nor the log repeat the text. The console's call runs on its own
  thread, one at a time, in a slot apart from the pairing toast's: a call that
  hangs costs one thread, further notices and, for the 2 s NOVA waits for it,
  the other answers of the connection that sent it (free disk space included).
- Listener self-heal (protocol 1.0 behaviour, no new capability): a listening
  socket that fails (poll reports an error, or `accept()` fails other than
  for one connection or for lack of descriptors) is closed and opened again
  on the same address and port, with backoff from 250 ms to 8 s; the
  `listener` health check is `degraded` meanwhile. It used to spin on the
  broken socket. The same address means LAN access is never widened by a
  reopen. Build verified and host-tested with an injected failure only; the
  rest-mode run (HARDWARE_TEST_PLAN.md A8) is still to do.
- Draft 1.2 `klog.read` (`READ_KERNEL_LOG`, privileged): the relay redacts
  each line (v1, as for `discovery.probe`) before it is kept, so the ring never
  holds an unredacted line; at most 2000 lines, one reconnect attempt every
  5 s. The content is still system-wide and the rule is a floor, so the scope
  stays privileged.
- Draft 1.2 `discovery.probe` (`features.discovery`, off by default on a
  console): a client with the opt-in `READ_DISCOVERY` reads a fixed list of
  14 values (nine sysctl values by MIB, firmware, temperatures, whether a
  title runs and its id, never its name). Strings pass redaction v1 (nova-sdk
  PROTOCOL.md §10.5) inside NOVA before the reply is built: accounts, MAC and
  IP addresses, paths, long hex runs and serial-like words become tags, and
  values over 1024 code points are withheld. The rule is a floor that removes
  more than it must; the log gets key statuses, never values. One probe per
  device in 10 s.
- Draft 1.2 `storage.getSpace` (`features.disk_space`, off by default): any
  paired client with the default `READ_TELEMETRY` can ask how much room one of
  ten named disks has. A name is matched against a closed list and NOVA maps it
  to its place, so no path crosses the protocol in either direction; the error
  for anything else does not repeat it. It is one `statfs()` call: nothing is
  opened, listed or written. A drive that does not answer holds one thread,
  whatever clients ask, and its own requests get `CAPABILITY_UNAVAILABLE`
  after 2 s; it never holds a connection, another disk or the shutdown.
  Requests that wait count towards the 64 in flight per connection.
- Draft 1.2 `remoteplay.*` (`features.remote_play`, off by default, not hardware
  tested): a device with `PAIR_REMOTE_PLAY` gets the account ids of the users
  signed in and can register a Remote Play client with nobody at the console
  confirming it again. That is what the approval on the TV at pairing allows.
  Every PIN is announced on the TV, and only the notice tells: whether a toast
  shows during a game is not known. Revoking the device stops new PINs, not the
  clients already registered; those are removed in the console's own settings.
  The answers cross the LAN as everything else does (no confidentiality, above):
  a PIN read there can be used while it lives, which is why it lives 120 s at
  most and `register.end` invalidates it at once. A device that begins again and
  again keeps the others from registering (removing it: L4). If NOVA is killed
  instead of stopped, or the console refuses to forget a PIN, the PIN can live
  on: one source reports that the console never ends one by itself. NOVA tells
  it again before the next PIN and, after a refusal, when it stops. The functions behind it are not in the SDKs' headers
  (COMPATIBILITY_MATRIX.md, "Per-function exceptions"): a wrong prototype would
  be a memory error inside NOVA. NOVA writes no setting or registry value, does
  not sign in, activate or change an account, does not change its own
  credentials and ends no Remote Play session.
- Console-specific behaviour (file permissions, socket limits, notification
  delivery) is unverified: partial runs on one PS4 showed notices and the
  pairing toast there, not their limits, and nothing has run on a PS5.
