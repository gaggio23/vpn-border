# Changelog

## 0.1.1 (unreleased)

- Retry failed D-Bus synchronization with backoff and reconnect after prolonged bus loss.
- Validate the monitored NetworkManager profile at startup and recheck it after changes.
- Recreate compositor-dismissed strips with a retry limit and cancel reconciliation on teardown.
- Require visible opacity and allow one preview per Wayland display.
- Add isolated regression tests for recovery, profile validation, event bursts and strip dismissal.

## 0.1.0

- Display configurable Wayland border strips for one NetworkManager VPN profile, with a standalone preview mode.
- Recover from transient D-Bus failures and resynchronize after sleep or a NetworkManager restart.
- Provide CMake builds, isolated Qt tests, an Arch package recipe and a systemd user service.
