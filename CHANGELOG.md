# Changelog

All notable changes to NOVA-HEN. Versions follow SemVer independently of the
protocol version.

## Unreleased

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
