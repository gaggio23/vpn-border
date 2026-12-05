# vpn-border

`vpn-border` draws a solid, click-through border around each active monitor while a specific NetworkManager VPN is connecting, connected or disconnecting. It matches one VPN profile by UUID, so a separate VPN such as NordVPN does not control the indicator. The default is an opaque amber border three logical pixels wide.

This is a visual awareness indicator. Network traffic continues independently of the border, and the app provides no VPN kill switch or security enforcement. The executable reads profile and active-connection metadata from the local system D-Bus. It does not activate or modify connections, read VPN credentials, capture the screen, inspect traffic or send telemetry. It runs as the desktop user.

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

`--help` displays usage and `--version` displays the build version. Pass `--config /path/to/config.ini` to use another file. Preview mode uses the file's appearance and ignores the VPN setting. With no default file, preview uses the built-in appearance. An explicitly supplied path must exist. One preview instance can run per Wayland display. Prefer running it while the normal service is stopped so the two borders do not overlap.

## Configure the monitored VPN

```bash
config_dir="${XDG_CONFIG_HOME:-$HOME/.config}/vpn-border"
mkdir -p "$config_dir"
cp -n config/config.ini.example "$config_dir/config.ini"
nmcli -f NAME,UUID,TYPE connection show
${EDITOR:-vi} "$config_dir/config.ini"
```

Replace `00000000-0000-0000-0000-000000000000` with the UUID of the NetworkManager profile you want to monitor. Look for a row of type `vpn`, such as an OpenVPN profile. Use the displayed name to find the row, then copy its UUID. You can try normal operation in the foreground with `./build/vpn-border`.

| Setting | Accepted values | Default |
| --- | --- | --- |
| `[vpn] uuid` | Nonzero UUID in `8-4-4-4-12` hexadecimal form, case-insensitive. Required in normal mode. | Required |
| `[border] color` | Six-digit RGB hex with a leading `#`, such as `#FFB74D`. | `#FFB74D` |
| `[border] thickness` | Integer 1–64 logical pixels. Clamped on unusually small outputs so the strips fit. | `3` |
| `[border] opacity` | Decimal number from 1/255 (one alpha step in the 8-bit raster buffer) to `1` (opaque). Use `0.004` or higher. | `1.0` |

Restart the application after editing its INI file. Keep your local configuration out of the repository.

## Install

The installed `local.vpn_border.desktop` supplies the application ID that Qt registers with XDG Desktop Portal. `NoDisplay=true` keeps the entry out of application menus. Automatic startup uses the systemd user unit. For a build-tree preview, the portal can still report a registration warning if the desktop file is outside its XDG search paths. [XDG Desktop Portal Registry](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.host.portal.Registry.html)

### User-local install

Configure the prefix at build time so the user unit and desktop entry get the correct absolute executable path. The files go in the systemd user unit and XDG application search paths. A separate `build-local` directory keeps the test build available.

```bash
cmake -S . -B build-local -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local" \
  -DVPN_BORDER_SYSTEMD_USER_UNIT_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/systemd/user" \
  -DVPN_BORDER_DESKTOP_ENTRY_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
cmake --build build-local --parallel
cmake --install build-local
"$HOME/.local/bin/vpn-border" --preview
```

### Arch package

The [PKGBUILD](packaging/PKGBUILD) consumes a local source archive. Its checksum is skipped for this checkout-based workflow. The archive command includes only project files and the example configuration. Run these commands from the repository root as the desktop user. `makepkg -i` prompts for privileges when it installs the package.

```bash
tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
  --transform='s|^|vpn-border-0.1.4/|' -cf - \
  CMakeLists.txt LICENSE README.md CHANGELOG.md src tests config/config.ini.example systemd \
  packaging/vpn-border.desktop.in \
  | gzip -n > packaging/vpn-border-0.1.4.tar.gz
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

- **Configuration.** `config.cpp` loads and validates the INI file using QSettings. The entry point validates the INI file before opening a display. Normal and preview modes each lock per Wayland display. SIGINT and SIGTERM trigger clean shutdown through the Qt event loop.
- **Profile validation.** Normal mode calls Settings `GetConnectionByUuid` and `GetSettings` for the configured profile. The latter omits secrets. The app checks `connection.uuid` and `connection.type` and retains only the validated owner and object path. NetworkManager can deny access to restricted profiles, which leaves validation uncertain. A confirmed missing UUID or a profile type other than `vpn` exits with status 78 at startup. After successful validation, removal or replacement triggers revalidation without exiting. [NetworkManager Settings API](https://networkmanager.dev/docs/api/latest/gdbus-org.freedesktop.NetworkManager.Settings.html), [profile Settings API](https://networkmanager.dev/docs/api/latest/gdbus-org.freedesktop.NetworkManager.Settings.Connection.html)
- **NetworkManager.** `vpn_monitor.cpp` subscribes before discovery and reads `ActiveConnections` and active-connection properties asynchronously. Each snapshot uses the daemon's unique bus name and a generation number. The monitor drains outstanding calls before starting another snapshot. State signals from unrelated active connections can be ignored once their UUIDs are known. Ownership changes, relevant Settings or connection signals, and logind resume trigger synchronization.
- **State.** A matching VPN object's active-connection states `ACTIVATING`, `ACTIVATED` and `DEACTIVATING` keep the border on. `DEACTIVATED` or confirmed absence turns it off. If the active state is unknown, the VPN-specific state can identify preparation, authentication, connection, activation, failure or disconnection. The active-connection state takes precedence when known because it describes teardown explicitly. If several active objects share the configured UUID, any matching active object keeps the border visible. [Active connection API](https://networkmanager.dev/docs/api/latest/gdbus-org.freedesktop.NetworkManager.Connection.Active.html), [active-state enum](https://networkmanager.dev/docs/api/latest/nm-dbus-types.html), [VPN-state enum](https://networkmanager.dev/docs/api/latest/nm-vpn-dbus-types.html)
- **Uncertainty.** An unresolved object can prevent the app from confirming disconnection. A brief failure preserves the current border visibility. If a snapshot is still unresolved after five seconds, the app logs a warning and shows the border. While synchronization fails, retries back off through 250 ms, 750 ms, 1,750 ms, 5 s, 10 s, 30 s and 60 s. Recovery continues at the 60 s cap and reopens the bus connection when needed. A successful snapshot cancels retries, so healthy operation is driven by signals.
- **Rendering.** `border_manager.cpp` manages four `border_surface.cpp` windows per output while visible. LayerShellQt anchors the strips to the output with overlay stacking, exclusive zone `-1`, and no keyboard interactivity. Qt Wayland creates an empty Wayland input region. Top and bottom own the corners and the sides leave matching margins, so translucent strips do not overlap. KWin supplies the stretched dimension. Expose, size and scale changes request a queued draw, and `QBackingStore` handles device scaling. A one-logical-pixel border uses a two-logical-pixel surface and paints the outer pixel, with transparent padding on the inside. Hiding the border destroys its windows and backing stores. After a compositor dismissal, the affected edge retries after 100 ms, 500 ms and 2 s. Continued dismissal logs a warning and increases the delay to 5, 10, 20, 40 and then 60 seconds between attempts. Retries stop when the edge is restored, the output is removed or the border is no longer needed. [LayerShellQt surface setup](https://github.com/KDE/layer-shell-qt/blob/v6.8.3/src/qwaylandlayersurface.cpp), [Qt Wayland input region](https://codebrowser.dev/qt6/qtbase/src/plugins/platforms/wayland/qwaylandwindow.cpp.html#_ZN15QtWaylandClient14QWaylandWindow17updateInputRegionEv), [KWin layer arrangement](https://github.com/KDE/kwin/blob/v6.8.3/src/layershellv1integration.cpp)
- **Dismissal policy.** The layer-shell `closed` event has no reason code. The protocol allows the client to destroy the closed surface and request a new one. Each retry uses the same layer-shell role and leaves visibility and security policy to the compositor. An edge can remain absent while the compositor continues to reject its surfaces. [Layer-shell protocol](https://github.com/swaywm/wlr-protocols/blob/master/unstable/wlr-layer-shell-unstable-v1.xml#L312)

## Troubleshooting and limitations

| Symptom | Check |
| --- | --- |
| Invalid, missing or unsupported profile | Use a UUID for a profile of type `vpn` from `nmcli -f NAME,UUID,TYPE connection show`. Restart the service after updating the file. Preview is available without a profile. |
| No Wayland display | Launch from a Plasma Wayland terminal. Check the user service environment with `systemctl --user show-environment \| grep -E '^(WAYLAND_DISPLAY\|XDG_RUNTIME_DIR)='`. If they are missing, try a fresh graphical login. |
| Wayland compositor lacks layer shell | Try `wayland-info` and look for `zwlr_layer_shell_v1`. The executable exits if the protocol is unavailable. |
| Border remains visible after a VPN disconnects | Check for a second active object with the configured UUID and look for an unknown-state warning in the journal. During an unresolved D-Bus outage the border is intentionally conservative. |
| Border never shows for a VPN | Verify that its active NetworkManager connection is marked as a VPN. A separately managed VPN or a connection that NetworkManager reports as a non-VPN, such as a native WireGuard profile, does not drive the indicator. Try preview to check appearance and Wayland support. |
| An instance is already running | Check `systemctl --user status vpn-border.service` or stop the corresponding foreground process. Normal and preview modes each allow one instance per display. |
| Restart limit reached | Fix the reported problem, then run `systemctl --user reset-failed vpn-border.service` and `systemctl --user start vpn-border.service`. |

KWin controls stacking, including security-sensitive surfaces such as the lock screen. Other layer-shell overlays can affect what is visible at a given moment. The systemd user manager has one shared session environment per user. Automatic startup targets the active Plasma graphical session; separate manually launched processes can use different Wayland displays. Other compositor or distribution combinations require independent validation.

## Validation and performance

Automated Qt tests cover INI parsing and opacity, profile validation and replacement, VPN transitions, sustained unrelated state signals, stale replies, recovery from private D-Bus and NetworkManager outages, and cancellation of retries. The monitor tests use private buses. The offscreen Qt tests exercise recovery after rapid retries, backoff during persistent dismissal, independent recovery of multiple edges, and cancellation on hide, output removal and shutdown. The GitHub Actions workflow pins its Arch container, package archive and checkout action.

On Arch x86-64 with Qt 6.12.1, Plasma/KWin and LayerShellQt 6.8.3, NetworkManager 1.58.1 installed and NVIDIA driver 620.85.02, a Wayland protocol trace verified eight overlay surfaces across two outputs, with an empty input region and disabled keyboard interactivity for each. At 50% opacity the trace showed one shared-memory buffer per strip, including at a preferred 1.7× scale, and all eight layer roles and buffers were released on disconnect. A mock supplied VPN states without touching the live NetworkManager service.

Process measurements came from the optimized 0.1.1 build in normal mode. A private D-Bus mock drove the same process through startup, connection and teardown. Each sample followed a 0.7-second settle period and covered 20 seconds. No additional NetworkManager Settings, active-list or active-state reads occurred during those intervals. The separate Wayland trace showed no steady-state buffer attachments.

| State | RSS (KiB) | PSS (KiB) | USS (KiB) | CPU ticks over 20 s |
| --- | ---: | ---: | ---: | ---: |
| Hidden at startup | 49,228 | 8,748 | 7,100 | 0 |
| Visible on two monitors | 52,024 | 9,789 | 7,112 | 0 |
| Hidden after disconnect | 50,268 | 8,916 | 7,120 | 0 |

RSS counts all resident mapped pages, including shared pages. PSS assigns a proportional share of shared pages to the process. USS here is `Private_Clean + Private_Dirty` from `/proc/<pid>/smaps_rollup`. Compare samples after startup and each transition have settled. For CPU, compare the change in user and system ticks in `/proc/<pid>/stat` over an idle interval, using `getconf CLK_TCK` to convert ticks to seconds.

The raster strips use shared-memory buffers. KWin 6.8.3 requires a DMA-BUF for a direct-scanout candidate and can fall back to compositing its scene if hardware layer assignment fails. From that implementation, visible strips can affect fullscreen scanout or compositor work even while the client is idle. Fullscreen scanout, KWin GPU load and power consumption still require measurement with an eligible fullscreen workload on the target hardware. [KWin direct scanout and layer fallback](https://github.com/KDE/kwin/blob/v6.8.3/src/compositor.cpp#L425)

### Mixed-scale one-pixel regression

Version 0.1.2 could enter a feedback loop on KWin 6.8.3 at a mixed-scale seam. On the test desktop, the right strip of the 1920×1080 output at 1× bordered a 3840×2160 output at 1.7×. KWin selects the window's target output from its center and snaps layer-shell geometry at the target scale. At the seam it alternated between the two scales. In a reproduction limited to about 0.24 seconds before SIGINT and capped at 256 KiB of trace, the same strip received 214 preferred-scale events alternating between 120 and 204, made 215 commits and received only three configure events. The trace contained 221 buffer allocations over all eight strips. SIGINT did not finish in the 120 ms grace period, so the watchdog killed the preview. [KWin output selection](https://github.com/KDE/kwin/blob/v6.8.3/src/workspace.cpp#L1141), [KWin layer-shell scale handling](https://github.com/KDE/kwin/blob/v6.8.3/src/layershellv1window.cpp#L244)

An isolated virtual KWin session reproduced the same loop. A GDB sample found the main thread in Qt Wayland's shared-memory buffer allocation, under scale dispatch in the running event loop. This identifies the source of the allocation churn and shutdown starvation. The bounded reproduction did not measure long-run memory growth. The fix keeps the strip center farther inside its output and keeps application painting out of Qt's synchronous expose callback. [Qt Wayland scale handling](https://github.com/qt/qtbase/blob/v6.12.1/src/plugins/platforms/wayland/qwaylandwindow.cpp), [Qt Wayland backing store](https://github.com/qt/qtbase/blob/v6.12.1/src/plugins/platforms/wayland/qwaylandshmbackingstore.cpp)

The corrected Release build was measured on the same live desktop with the 1× and 1.7× outputs. The process samples cover four steady seconds after startup. KWin samples cover three seconds before and after each preview and the same four seconds during preview. CPU percentages are relative to one logical CPU. Each preview had eight configure events and eight buffer allocations, no further commits or allocations during the steady interval, and released all eight buffers and surface roles on exit.

| Thickness (logical px) | App CPU | RSS / PSS / USS (KiB) | KWin CPU before / during / after | Signal to clean exit |
| --- | ---: | ---: | ---: | ---: |
| 1 | 0.0% | 51,204 / 9,627 / 7,020 | 21.6% / 20.5% / 10.0% | SIGINT, 32 ms |
| 2 | 0.0% | 51,172 / 9,621 / 7,020 | 9.0% / 22.0% / 9.3% | SIGTERM, 64 ms |
| 3 | 0.0% | 51,116 / 9,641 / 7,008 | 17.6% / 10.5% / 9.6% | SIGINT, 64 ms |

RSS, PSS and USS were unchanged between the start and end of each interval. KWin CPU varied with the live desktop workload. The observed runaway did not recur during the samples. Incremental compositor and GPU cost remain unmeasured. SIGINT and SIGTERM also exited cleanly in about 15 ms when sent during surface creation, before the first buffer allocation.

Virtual single-output runs exercised all three thicknesses at 1×, 1.25×, 1.7× and 2×. The isolated mixed-scale runs also exercised all three thicknesses. All recorded zero application CPU ticks during the steady sample, and virtual KWin used 0–0.8% CPU in those intervals. Run `bash tests/manual/kwin-thin-edge.sh ./build/vpn-border` to repeat the two-output regression. It configures only its isolated virtual KWin session, bounds each run and trace, and checks geometry, input regions, protocol traffic and cleanup. The bounded check fails on 0.1.2 with repeated buffer allocations and a missed shutdown deadline. Offscreen Qt tests also check that the padded edge paints only the configured width on each side.

### Isolated KWin dismissal check

Run `bash tests/manual/kwin-dismissal.sh ./build/vpn-border` on a system with KWin Wayland and `busctl`. The script starts a virtual KWin output with its own session bus and temporary XDG directories. It starts preview with no system bus or VPN profile, checks duplicate preview rejection, and asks the test compositor to close the top strip. The trace must show a single dismissal followed by one replacement strip. It leaves the host compositor and network alone. [KWin close implementation](https://github.com/KDE/kwin/blob/v6.8.3/src/layershellv1window.cpp#L196)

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
  "${XDG_DATA_HOME:-$HOME/.local/share}/applications/local.vpn_border.desktop" \
  "$HOME/.local/share/vpn-border/config.ini.example" \
  "$HOME/.local/share/licenses/vpn-border/LICENSE"
systemctl --user daemon-reload
```

If you no longer need your settings, remove `${XDG_CONFIG_HOME:-$HOME/.config}/vpn-border/config.ini` separately.

## License

This project uses the MIT license. The maintainer must supply the year and copyright holder in [LICENSE](LICENSE) before publication.
