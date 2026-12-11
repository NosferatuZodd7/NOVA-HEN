# NOVA Runtime security threat model

Scope: the NOVA Bridge server and the NOVA services behind it, protocol v1.0.
Verification level of everything below: implemented and covered by automated
tests on the Linux host build with a simulated platform. Nothing has been
verified on a console.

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
| Pairing code | console screen only, 120 s | grants a new device |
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
5. **Someone with the console in hand**: sees pairing codes, can approve scopes.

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

## Mitigations and their tests

| Threat | Mitigation | Test(s) |
|---|---|---|
| unauthenticated use of the API | pre-login whitelist: pairing, login, reduced `system.getInfo` | `security: unauthenticated_calls_are_rejected`, `bridge: hello_and_reduced_prelogin_info` |
| guessing the pairing code | 6 digits, 3 attempts then the pairing is cancelled, 120 s expiry, one pending pairing, bound to the connection that began it | `security: pairing_lockout_after_three_wrong_proofs`, `pairing_expires_after_120s_and_is_single_and_bound` |
| login brute force | HMAC proof over a fresh server nonce; 5 failed logins / wrong pairing proofs per minute per address (an unknown `pairing_id` is `NOT_FOUND` and not counted: no proof is checked for it) -> `RATE_LIMITED`; same error for unknown, revoked and wrong proof | `security: wrong_login_proof_and_unknown_device`, `failed_logins_are_rate_limited_per_address`, `unknown_pairing_id_is_not_found_and_not_counted` |
| proof replay on another connection | proof depends on the per-connection `server_nonce` | `security: wrong_login_proof_and_unknown_device` |
| request replay / tampering | strictly increasing `seq`, HMAC `mac` with the session key, constant-time compare; failure -> `REPLAY_DETECTED` and close | `security: replay_repeated_seq_closes`, `replay_bad_or_missing_mac_closes` |
| stolen session after expiry | 1 h sessions; a correctly signed request after expiry gets `SESSION_EXPIRED` and is not executed, events stop, the next message closes the connection; no re-login on it (would reuse the session key); a bad signature is still `REPLAY_DETECTED` | `security: session_expires_after_one_hour`, `expired_session_with_bad_signature_is_replay` |
| lost or compromised client | revocation (console action or `ADMIN_OPERATIONS`) closes the device's connections (after the revoke answer) and blocks login | `security: revoked_device_session_is_closed`, `bridge: admin_device_management_and_revocation` |
| no secure random source on a console (unverified whether a payload can read `/dev/urandom`) | RNG probed at start and on every failure; while it fails, pairing and login are refused with `CAPABILITY_UNAVAILABLE`, the `rng` health check is `failing`, the hello keeps a placeholder nonce that is never used; no weaker fallback | `security: no_random_source_at_startup_refuses_pairing_and_login`, `random_source_failing_later_disables_pairing_and_login` |
| over-privileged clients | default scopes per client kind; `MANAGE_PLUGINS` / `ADMIN_OPERATIONS` only after console approval, asked only after a valid pairing proof | `security: scope_denial`, `elevated_scopes_need_console_approval`, `bridge: permission_defaults_and_elevation` |
| malformed input | strict envelope decoding, parameter validation, JSON depth limit (NOVA-SDK) | `security: malformed_and_oversized_messages` |
| memory exhaustion | 256 KiB message limit (close 1009), 8 KiB handshake limit with 5 s timeout, 64 in flight, max 8 connections (503), bounded job history, log ring and notification list | `security: malformed_and_oversized_messages`, `transport: oversized_frame_closes_1009`, `connection_limit_and_graceful_shutdown` |
| request floods | 20 req/s per connection, burst 40 | `security: request_rate_limit_per_connection` |
| secrets in logs or reports | redaction of secret-like keys and long hex runs at log time and again in reports; secrets never logged | `common: redaction_masks_secrets`, `bridge: device_registry_persists_and_is_private` |
| device secrets on disk read by other users | `devices.json` written 0600, atomic writes | `bridge: device_registry_persists_and_is_private` |
| profile used to widen exposure | profiles may only set `logging.level`, `plugins.autoload`, `telemetry.poll_interval_ms`; strict validation; snapshot/rollback | `profiles: profiles_cannot_touch_security_or_bridge`, `rollback_when_hook_fails` |
| path traversal | storage only through allow-listed roots; update packages and manifests reject absolute paths and `..` | `services: storage_only_allow_listed_roots`, `update_rejects_path_escape_and_bad_manifest` |
| tampered update package | SHA-256 of every staged copy checked against the manifest before an atomic rename; previous version kept | `services: update_verify_failure_leaves_current_untouched`, `update_stage_verify_and_keep_previous` |
| crash-looping plugin | consecutive-failure count, quarantine after 3, safe mode after an unclean shutdown | `services: plugin_quarantine_after_repeated_failures`, `recovery_detects_unclean_shutdown_and_restores_config` |
| fake capabilities | manifest built from provider declarations; unsupported -> `CAPABILITY_UNSUPPORTED` | `bridge: capabilities_come_from_provider_declarations`, `services: host_outcomes_are_typed_never_fake` |

## Residual risks

- No confidentiality on the LAN (above).
- Device secrets are stored unencrypted in the data directory (0600). Another
  payload running with the same rights can read them. The console offers no
  per-application secure storage NOVA can rely on.
- Plugins are not isolated from the NOVA process; quarantine only stops loading
  a plugin that keeps failing.
- The deadline check runs after a handler: a request answered with
  `DEADLINE_EXCEEDED` may still have had its effect.
- The console UI for pairing codes and approvals is only as trustworthy as the
  hosting environment's notification path.
- Nothing has been tested on a console; console-specific behaviour (file
  permissions, socket limits, notification delivery) is unverified.
