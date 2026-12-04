# vpn-border

`vpn-border` draws a solid, click-through border around each active monitor while a specific NetworkManager VPN is connecting, connected or disconnecting. It matches one VPN profile by UUID, so a separate VPN such as NordVPN does not control the indicator. The default is an opaque amber border three logical pixels wide.

This is a visual awareness indicator. Network traffic continues independently of the border, and the app provides no VPN kill switch or security enforcement. The executable reads active-connection metadata from the local system D-Bus. It does not activate or modify connections, read VPN credentials, capture the screen, inspect traffic or send telemetry. It runs as the desktop user.

## Build and preview

The target desktop is KDE Plasma 6 on Wayland with KWin and NetworkManager. The build requires a C++20 compiler, CMake 3.24+, Qt 6.8+ (Core, Gui, D-Bus and the Wayland platform plugin), LayerShellQt 6.6+, Wayland client headers and pkg-config. Qt Test and `dbus-run-session` are required for tests. Use Qt and LayerShellQt packages built for each other. X11 is outside the supported scope.

On an up-to-date Arch Linux system, install the dependencies with:

```bash
sudo pacman -S --needed base-devel cmake pkgconf qt6-base qt6-wayland layer-shell-qt wayland dbus networkmanager
```

Run from the checkout. The preview needs a graphical Wayland session and works without a VPN UUID. Press Ctrl+C to close it.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/vpn-border --preview
```

`--help` displays usage and `--version` displays the build version. Pass `--config /path/to/config.ini` to use another file. Preview mode uses the file's appearance and ignores the VPN setting. With no default file, preview uses the built-in appearance. An explicitly supplied path must exist.

## Configure the monitored VPN

```bash
config_dir="${XDG_CONFIG_HOME:-$HOME/.config}/vpn-border"
mkdir -p "$config_dir"
cp -n config/config.ini.example "$config_dir/config.ini"
nmcli -f NAME,UUID,TYPE connection show
${EDITOR:-vi} "$config_dir/config.ini"
```

Replace `00000000-0000-0000-0000-000000000000` with the UUID of the NetworkManager VPN profile you want to monitor. For an OpenVPN profile, look for a `vpn` row. Use the displayed name to find the row, then copy its UUID. You can try normal operation in the foreground with `./build/vpn-border`.

| Setting | Accepted values | Default |
| --- | --- | --- |
| `[vpn] uuid` | Nonzero UUID in `8-4-4-4-12` hexadecimal form, case-insensitive. Required in normal mode. | Required |
| `[border] color` | Six-digit RGB hex with a leading `#`, such as `#FFB74D`. | `#FFB74D` |
| `[border] thickness` | Integer 1–64 logical pixels. Clamped on unusually small outputs so the strips fit. | `3` |
| `[border] opacity` | Decimal number from `0` (fully transparent) to `1` (opaque). At `0` the app creates no border surfaces. | `1.0` |

Restart the application after editing its INI file. Keep your local configuration out of the repository.

## Install

### User-local install

Configure the prefix at build time so the user unit gets the correct absolute executable path. The unit goes in the systemd user unit search path. A separate `build-local` directory keeps the test build available.

```bash
cmake -S . -B build-local -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local" \
  -DVPN_BORDER_SYSTEMD_USER_UNIT_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/systemd/user"
cmake --build build-local --parallel
cmake --install build-local
"$HOME/.local/bin/vpn-border" --preview
```

### Arch package

The [PKGBUILD](packaging/PKGBUILD) consumes a local source archive. Its checksum is skipped for this checkout-based workflow. The archive command includes only project files and the example configuration. Run these commands from the repository root as the desktop user. `makepkg -i` prompts for privileges when it installs the package.

```bash
tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
  --transform='s|^|vpn-border-0.1.0/|' -cf - \
  CMakeLists.txt LICENSE README.md CHANGELOG.md src tests config/config.ini.example systemd \
  | gzip -n > packaging/vpn-border-0.1.0.tar.gz
(cd packaging && makepkg -i)
```

### Automatic startup

After configuring the UUID, run from a terminal in your Plasma Wayland session:

```bash
systemctl --user daemon-reload
systemctl --user enable --now vpn-border.service
systemctl --user status vpn-border.service
journalctl --user -u vpn-border.service
```

The unit follows `graphical-session.target` and reads `XDG_CONFIG_HOME` from the systemd user manager environment. It restarts after unexpected failures, with a start rate limit. An invalid configuration exits with status 78 and suppresses automatic restart. If you have enabled the service and edit the configuration, apply it with `systemctl --user restart vpn-border.service`. Use `systemctl --user disable --now vpn-border.service` to turn off automatic startup and stop the process.

## How it works

- **Configuration.** `config.cpp` loads and validates the INI file using QSettings. The entry point validates before opening a display. Normal mode locks per Wayland display. SIGINT and SIGTERM trigger clean shutdown through the Qt event loop.
- **NetworkManager.** `vpn_monitor.cpp` installs D-Bus subscriptions before discovery. It reads `ActiveConnections` and the referenced active-connection properties asynchronously. Ownership changes, relevant property or state signals, and logind resume trigger a new snapshot. Each snapshot uses the daemon's unique bus name and a generation number. Signals invalidate scans already in flight, and replacing the daemon cannot make a late reply current again.
- **State.** A matching VPN object's active-connection states `ACTIVATING`, `ACTIVATED` and `DEACTIVATING` keep the border on. `DEACTIVATED` or confirmed absence turns it off. If the active state is unknown, the VPN-specific state can identify preparation, authentication, connection, activation, failure or disconnection. The active-connection state takes precedence when known because it describes teardown explicitly. If several active objects share the configured UUID, any matching active object keeps the border visible. [Active connection API](https://networkmanager.dev/docs/api/latest/gdbus-org.freedesktop.NetworkManager.Connection.Active.html), [active-state enum](https://networkmanager.dev/docs/api/latest/nm-dbus-types.html), [VPN-state enum](https://networkmanager.dev/docs/api/latest/nm-vpn-dbus-types.html)
- **Uncertainty.** An unresolved object can prevent the app from confirming disconnection. A brief failure preserves the current border visibility. If a snapshot is still unresolved after five seconds, the app logs a warning and shows the border. A failure can trigger three retries with 250 ms, 750 ms and 1,750 ms delays between attempts. After those attempts it waits for an event such as a NetworkManager ownership change, a state signal or resume. An entire system bus outage that outlasts all reconnect attempts may need a process restart.
- **Rendering.** `border_manager.cpp` manages four `border_surface.cpp` windows per output while visible. LayerShellQt anchors the strips to the output with overlay stacking, exclusive zone `-1`, and no keyboard interactivity. Qt Wayland creates an empty Wayland input region. Top and bottom own the corners and the sides leave matching margins, so translucent strips do not overlap. KWin supplies the stretched dimension and `QBackingStore` handles device scaling and draws on expose, size and scale changes. Hiding the border destroys its windows and backing stores. [LayerShellQt surface setup](https://github.com/KDE/layer-shell-qt/blob/v6.8.3/src/qwaylandlayersurface.cpp), [Qt Wayland input region](https://codebrowser.dev/qt6/qtbase/src/plugins/platforms/wayland/qwaylandwindow.cpp.html#_ZN15QtWaylandClient14QWaylandWindow17updateInputRegionEv), [KWin layer arrangement](https://github.com/KDE/kwin/blob/v6.8.3/src/layershellv1integration.cpp)

## Troubleshooting and limitations

| Symptom | Check |
| --- | --- |
| Invalid or missing UUID | Use a real UUID from `nmcli -f NAME,UUID,TYPE connection show`, or use `--preview` for an appearance test. Restart the service after correcting the file. |
| No Wayland display | Launch from a Plasma Wayland terminal. Check the user service environment with `systemctl --user show-environment \| grep -E '^(WAYLAND_DISPLAY\|XDG_RUNTIME_DIR)='`. If they are missing, try a fresh graphical login. |
| Wayland compositor lacks layer shell | Try `wayland-info` and look for `zwlr_layer_shell_v1`. The executable exits if the protocol is unavailable. |
| Border remains visible after a VPN disconnects | Check for a second active object with the configured UUID and look for an unknown-state warning in the journal. During an unresolved D-Bus outage the border is intentionally conservative. |
| Border never shows for a VPN | Verify that its active NetworkManager connection is marked as a VPN. A separately managed VPN or a connection that NetworkManager reports as a non-VPN, such as a native WireGuard profile, does not drive the indicator. Also check opacity and try preview. |
| A normal instance is already running | Use `systemctl --user status vpn-border.service` or stop the foreground process. Preview can run independently. |
| Restart limit reached | Fix the reported problem, then run `systemctl --user reset-failed vpn-border.service` and `systemctl --user start vpn-border.service`. |

KWin controls stacking, including security-sensitive surfaces such as the lock screen. Other layer-shell overlays can affect what is visible at a given moment. The systemd user manager has one shared session environment per user. Automatic startup targets the active Plasma graphical session; separate manually launched processes can use different Wayland displays. Other compositor or distribution combinations require independent validation.

## Validation and performance

Automated Qt tests cover INI parsing, defaults, XDG location, UUID filtering, VPN transitions and fallback, simultaneous VPNs, startup discovery, redundant events, service loss and replacement, bounded uncertainty and recovery, resume, and delayed replies. The monitor tests run against a mock on a private D-Bus and require no compositor. The GitHub Actions workflow pins its Arch container, package archive and checkout action.

On Arch x86-64 with Qt 6.12.1, Plasma/KWin and LayerShellQt 6.8.3, NetworkManager 1.58.1 installed and NVIDIA driver 620.85.02, a Wayland protocol trace verified eight overlay surfaces across two outputs, with an empty input region and disabled keyboard interactivity for each. At 50% opacity the trace showed one shared-memory buffer per strip, including at a preferred 1.7× scale, and all eight layer roles and buffers were released on disconnect. A mock supplied VPN states without touching the live NetworkManager service.

Process measurements came from an optimized build in normal mode. A private D-Bus mock drove the same process through startup, connection and teardown. Each sample followed a 0.7-second settle period and covered 10 seconds. No additional NetworkManager list or property reads occurred during those intervals. The separate Wayland trace showed no steady-state buffer attachments.

| State | RSS (KiB) | PSS (KiB) | USS (KiB) | CPU ticks over 10 s |
| --- | ---: | ---: | ---: | ---: |
| Hidden at startup | 49,052 | 8,932 | 7,020 | 0 |
| Visible on two monitors | 51,860 | 9,999 | 7,044 | 0 |
| Hidden after disconnect | 50,100 | 9,098 | 7,044 | 0 |

RSS counts all resident mapped pages, including shared pages. PSS assigns a proportional share of shared pages to the process. USS here is `Private_Clean + Private_Dirty` from `/proc/<pid>/smaps_rollup`. Compare samples after startup and each transition have settled. For CPU, compare the change in user and system ticks in `/proc/<pid>/stat` over an idle interval, using `getconf CLK_TCK` to convert ticks to seconds.

The raster strips use shared-memory buffers. KWin 6.8.3 requires a DMA-BUF for a direct-scanout candidate and can fall back to compositing its scene if hardware layer assignment fails. From that implementation, visible strips can affect fullscreen scanout or compositor work even while the client is idle. Fullscreen scanout, KWin GPU load and power consumption still require measurement with an eligible fullscreen workload on the target hardware. [KWin direct scanout and layer fallback](https://github.com/KDE/kwin/blob/v6.8.3/src/compositor.cpp#L425)

### Manual integration checklist

Run in the target desktop using a test profile or with permission to interrupt the relevant services and connections.

- [ ] Connect and disconnect the monitored corporate VPN. Check connecting, active and disconnecting visibility. Try a failed activation and start the app while the VPN is already active.
- [ ] Run NordVPN alone. Where concurrent VPNs are supported, connect both and disconnect the monitored VPN while NordVPN stays active.
- [ ] Run `--preview` before setting a UUID, check default and custom appearance, then press Ctrl+C and confirm the border disappears.
- [ ] Check ordinary, maximized and fullscreen windows, panels, and any configured screen-edge actions. Click, scroll, drag and resize at all edges and corners. Verify keyboard focus and the taskbar, switcher and pager.
- [ ] Switch virtual desktops and KDE Activities. Hotplug a monitor, change resolution, rotate a display and try mixed fractional scaling. At partial opacity, inspect all corners for seams or doubled color.
- [ ] Test lock/unlock, suspend/resume and logout/login. Verify systemd crash recovery and recovery after a NetworkManager restart. Correct an invalid UUID configuration and restart the service.
- [ ] Measure idle CPU, RSS, PSS and USS with the border visible and hidden, including just after teardown. Verify the removal of Wayland buffers and look for steady-state D-Bus or frame traffic. Compare fullscreen direct scanout and compositor/GPU overhead with the same workload in both states.

## Uninstall

Disable the unit first with `systemctl --user disable --now vpn-border.service`. For the Arch package, run `sudo pacman -R vpn-border`. For the user-local install shown above:

```bash
rm -- "$HOME/.local/bin/vpn-border" \
  "${XDG_DATA_HOME:-$HOME/.local/share}/systemd/user/vpn-border.service" \
  "$HOME/.local/share/vpn-border/config.ini.example" \
  "$HOME/.local/share/licenses/vpn-border/LICENSE"
systemctl --user daemon-reload
```

If you no longer need your settings, remove `${XDG_CONFIG_HOME:-$HOME/.config}/vpn-border/config.ini` separately.

## License

This project uses the MIT license. The maintainer must supply the year and copyright holder in [LICENSE](LICENSE) before publication.
