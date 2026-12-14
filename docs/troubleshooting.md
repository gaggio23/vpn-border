# Troubleshooting

| Symptom | Check |
| --- | --- |
| Invalid, missing or unsupported profile | Find the UUID of a profile of type `vpn` with `nmcli -f NAME,UUID,TYPE connection show`. Restart the app after editing the config. Preview works without a profile. |
| No Wayland display | Launch from a Plasma Wayland terminal. Check the user service environment with `systemctl --user show-environment \| grep -E '^(WAYLAND_DISPLAY\|XDG_RUNTIME_DIR)='`. If the variables are missing, try a fresh graphical login. |
| Wayland compositor lacks layer shell | Run `wayland-info` and look for `zwlr_layer_shell_v1`. The executable exits when the protocol is unavailable. |
| Border stays visible after disconnect | Check for another active object with the configured UUID. Look for an unknown-state warning in the journal. During an unresolved D-Bus outage the border is intentionally conservative. |
| Border never shows for a VPN | Verify that NetworkManager reports the active connection as a VPN. Separately managed VPNs and profiles of other types, such as native WireGuard, do not drive the border. Preview checks appearance and compositor support independently. |
| Edge is missing | Check for a compositor dismissal warning in the journal. The app retries with backoff, and the compositor controls stacking and acceptance. |
| An instance is already running | Check service status or close the corresponding foreground process. Normal and preview modes each allow one instance per display. Run preview when the normal border is hidden to avoid overlapping strips. |
| Portal registration warning | Verify that `local.vpn_border.desktop` is installed in the XDG application search path. A checkout preview can log a warning if the matching desktop entry is unavailable. |
| Restart limit reached | Fix the reported problem, then run `systemctl --user reset-failed vpn-border.service` and `systemctl --user start vpn-border.service`. |

For service status and logs:

```bash
systemctl --user status vpn-border.service
journalctl --user -u vpn-border.service
```

The unit follows `graphical-session.target` and reads `XDG_CONFIG_HOME` from the systemd user manager environment. It restarts after unexpected failures, with a start rate limit. An invalid configuration exits with status 78 and suppresses automatic restart. If you have enabled the service and edit the configuration, apply it with `systemctl --user restart vpn-border.service`.

Review diagnostic output before sharing it. Remove profile UUIDs, connection names, usernames, home-directory paths, internal hostnames and other private details. Keep raw logs and protocol traces out of the repository.

## Compatibility limits

KWin controls stacking, including security-sensitive surfaces such as the lock screen. Other layer-shell overlays can affect visibility. The systemd user manager has one shared session environment per user. Automatic startup targets the active Plasma graphical session, while manually launched processes can use separate Wayland displays. Other compositor or distribution combinations require independent validation.

## Desktop portal registration warning during login

On some KDE Plasma and Qt configurations, the systemd journal may contain the following message during graphical session initialization:

```text
Failed to register with host portal QDBusError("org.freedesktop.portal.Error.Failed", "Could not register app ID: Connection already associated with an application ID")
```

This behaviour has also been observed in native KDE components, including Plasma Shell, KDED and PowerDevil.

### Impact

No functional impact on vpn-border has been observed. The application does not depend on XDG Desktop Portal registration for VPN monitoring or border rendering.

The following behaviours have been verified on an affected system:

- Automatic startup after reboot.
- Correct initial VPN state detection.
- Border appearance while the VPN is connecting.
- Persistent border while the VPN is connected.

### Recommended action

No corrective action is required if VPN monitoring and border rendering operate normally.

Adding portal dependencies, introducing artificial startup delays or suppressing Qt log messages is not recommended.

### Upstream reference

[KDE Bug #513595](https://bugs.kde.org/show_bug.cgi?id=513595)

### Affected environment

Observed with vpn-border v0.1.4 on Arch Linux, KWin 6.8.3, Qt 6.12.1 and XDG Desktop Portal 1.22.1.

This message is distinct from the missing application metadata warning addressed in vpn-border v0.1.4. The registration warning persisted during the December 5–14 observation period.

## Placeholder screen during display changes

Qt occasionally logged the following during display or session lifecycle changes on v0.1.4.

```text
There are no outputs - creating placeholder screen
```

The maintainer reported no functional regression. If outputs and borders return normally, no action is needed. If a border stays missing, check the active outputs and the service status as above.
