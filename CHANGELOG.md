# Changelog

## 0.1.4 (unreleased)

- Give Qt a stable desktop ID before startup and install its hidden desktop entry for XDG Desktop Portal registration.

## 0.1.3

- Stabilize one-logical-pixel borders at mixed-scale output seams with transparent inward padding.
- Queue expose-driven drawing and start preview from the Qt event loop so shutdown signals can be serviced during initialization.
- Add offscreen pixel checks and a bounded virtual KWin regression for one-, two- and three-pixel strips.

## 0.1.2

- Keep recovering compositor-dismissed edges after the rapid retries, with a delay capped at 60 seconds.
- Test slow recovery, persistent dismissal, independent edge recovery and cancellation on teardown.

## 0.1.1

- Retry failed D-Bus synchronization with backoff and reconnect after prolonged bus loss.
- Validate the monitored NetworkManager profile at startup and recheck it after changes.
- Recreate compositor-dismissed strips with a retry limit and cancel reconciliation on teardown.
- Require visible opacity and allow one preview per Wayland display.
- Add isolated regression tests for recovery, profile validation, event bursts and strip dismissal.

## 0.1.0

- Display configurable Wayland border strips for one NetworkManager VPN profile, with a standalone preview mode.
- Recover from transient D-Bus failures and resynchronize after sleep or a NetworkManager restart.
- Provide CMake builds, isolated Qt tests, an Arch package recipe and a systemd user service.
