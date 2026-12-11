# Changelog

All notable changes to the NOVA Runtime (repository `NOVA-HEN`). Versions follow SemVer independently of the
protocol version.

## Unreleased

- `tools/nova-watch`: host tool that pairs (code from stdin) or logs in with a
  stored credential (written owner-only), subscribes to every event and prints
  each as one JSON line; used by step A5 of the hardware test plan. Tested
  against `nova-bridge-host` (`tests/test_watch_tool.py`).
- Fix: a second copy that cannot bind the Bridge port no longer removes the
  running copy's `.running` marker on exit, so an unclean end of the running
  copy still means safe mode at the next start.
- `docs/HARDWARE_TEST_PLAN.md`: the step-by-step PS4/PS5 hardware test plan
  with a results template (nothing has run on a console yet). CI's console job
  now publishes each ELF with its SHA-256 as an artifact.
- Bridge emits `session.started` and `session.ended` (`{session_id, device_id}`);
  the manifest reports `events.session.started` / `events.session.ended`
  supported. `sessions.list` now lists only valid sessions (no connections
  without login, none expired or revoked), always with `device_id`,
  `client_name`, `client_kind`, and `started_at` = login time; the extra
  `authenticated` field is gone. `device.disconnected` is now also published
  when a revocation, replay check or expiry ended the connection.
- Docs and console messages present the product as the NOVA Runtime: not a
  homebrew enabler or activator, running on a console already in homebrew state
  by any activator, and depending on none. The repository slug `NOVA-HEN` and the
  `nova-hen-*.elf` file names stay (legacy).
- PS4 and PS5 payload builds (`nova-hen-ps4.elf`, `nova-hen-ps5.elf`) with the
  public ps4-payload-sdk v0.9 and ps5-payload-sdk v0.50 releases
  (`cmake/toolchains/ps4.cmake`, `ps5.cmake`); separate backends using only
  SDK-declared libc/POSIX calls; everything else reports Unsupported. Build
  verified only, never run on a console.
- File helpers in plain POSIX instead of `std::filesystem` (the payload libc
  lacks symbols libc++'s filesystem needs).
- CI: console cross-build job with pinned, checksummed SDK releases;
  NOVA-SDK conformance checks against the host Bridge.
- Bridge, per the decided contract: `auth.devices.revoke` returns the revoked
  `device_id` and answers before closing the device's connections (also the
  caller's); an unknown or expired `pairing_id` on `auth.pair.complete` is
  `NOT_FOUND` and no longer counts as a failed attempt.
- Random source probed at start: without it the Bridge refuses pairing and
  login (`CAPABILITY_UNAVAILABLE`) and reports a failing `rng` health check.
- Docs: minimum capability set for OrbisLink and OrbisLinkTV in
  `docs/COMPATIBILITY_MATRIX.md`.
- NOVA-SDK pinned by commit (`NOVA_SDK_COMMIT`, CI `NOVA_SDK_REF`), now
  `608526d` (MAC with `mac` last, `SESSION_EXPIRED`, params schema).
- Session expiry per the hardened contract: the signature is checked first; a
  correctly signed request after expiry gets `SESSION_EXPIRED` and is not
  executed; the next message closes the connection; no events after expiry.
- `events.subscribe` / `events.unsubscribe` answer `{"subscribed": [...]}` (was
  `subscriptions`) and take 1..32 patterns.
- Docs: architecture, security threat model, compatibility matrix, baseline
  builds, third-party notices; example config and profiles.

## 0.1.0 — 2026-12-11

- NOVA Bridge server implementing PROTOCOL.md v1.0: WebSocket transport (POSIX
  sockets, thread per connection, bounded), pairing with a 6-digit console code
  (3 attempts, 120 s), persisted device registry, login proof, session key,
  per-message seq/MAC with `REPLAY_DETECTED`, scopes with console approval for
  `MANAGE_PLUGINS` / `ADMIN_OPERATIONS`, capability manifest from provider
  declarations, rate limits, 256 KiB / 64 in-flight limits, events with
  monotonic seq and subscriptions.
- Services: structured logging with redaction and rotation, versioned config with
  validation and migration, event bus, JobManager with persistence and
  idempotency, transactional profiles, plugin health and quarantine, recovery,
  transactional update staging, telemetry with quality, diagnostics reports.
- Simulated host platform driven by JSON fixtures; `nova-bridge-host`.
- Tests: unit, security, transport and NOVA-SDK client integration (host only).
