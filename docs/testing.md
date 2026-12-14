# Testing

## Automated tests

Install the [build dependencies](installation.md#dependencies), then run:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

| Suite | Coverage |
| --- | --- |
| `config` | INI parsing, defaults, UUID validation, border thickness, color and opacity. |
| `vpn_monitor` | Profile validation and replacement, VPN transitions, irrelevant signals, stale replies, and recovery after D-Bus or NetworkManager outages. Uses mocks on private D-Bus instances. |
| `border_manager` | Offscreen Qt checks for the painted width on each edge, dismissal recovery, backoff, independent recovery of multiple edges, and cancellation on hide, output removal or shutdown. |

The [CI workflow](../.github/workflows/ci.yml) runs a Release build and the CTest suites with a pinned Arch Linux container image, dated Arch Linux Archive and commit-pinned checkout action. [Hosted CI passed on commit 280819c](https://github.com/gaggio23/vpn-border/actions/runs/47639676581).

The [rolling workflow](../.github/workflows/arch-rolling.yml) upgrades the Arch base image against current mirrors, builds in Release mode and runs CTest and both isolated KWin scripts. It runs Mondays at 05:17 UTC, on manual dispatch, on pushes of `v*` tags and on release publication. Dispatch it against the release candidate before tagging. Changes in packages or the container can affect the outcome. Use the pinned job as the reproducible baseline and investigate differences.

## Isolated KWin checks

Run these scripts after building, on a system with KWin Wayland and `busctl`. The mixed-scale script also uses `kscreen-doctor`. Arch provides these tools in `kwin`, `systemd` and `libkscreen`, respectively.

```bash
bash tests/manual/kwin-thin-edge.sh ./build/vpn-border
bash tests/manual/kwin-dismissal.sh ./build/vpn-border
```

Both scripts use temporary XDG directories, their own session bus and a virtual compositor. The mixed-scale regression sets up two virtual outputs at 1× and 1.7×, bounds each run and trace, and checks geometry, input regions, protocol traffic and cleanup at one, two and three logical pixels. The bounded check fails on v0.1.2 with repeated buffer allocations and a missed shutdown deadline. The [performance notes](performance.md#mixed-scale-one-pixel-regression) describe the reproduction and fix.

The dismissal script starts preview without a system bus or VPN profile, checks duplicate preview rejection, and asks the test compositor to close the top strip. The trace must show a single dismissal followed by one replacement strip. [KWin close implementation](https://github.com/KDE/kwin/blob/v6.8.3/src/layershellv1window.cpp#L196)

Both scripts require the adjacent `kwin-common.sh` helper. They print their temporary log directories and report an early KWin exit or a readiness timeout before starting preview. On failure, inspect `kwin.log` and `environment.log` first. The rolling job attempts both checks, prints bounded log tails and retains the isolated logs in a `kwin-diagnostics-*` artifact for seven days. Inspect and redact diagnostic output before sharing it.

Arch can ship `kwin_wayland` with `cap_sys_nice=ep`. When the test user's execution probe returns 126, that exact file capability is present and the container bounding set excludes it, the rolling job runs an ordinary executable copy without file capabilities. This leaves the packaged binary untouched and grants no container privileges. Check the probe status and executable path in the run log.

## Physical desktop validation

The maintainer reported the following results on Arch Linux x86-64 with KDE Plasma 6 on Wayland, KWin 6.8.3, Qt 6.12.1, LayerShellQt 6.8.3, NetworkManager and the proprietary NVIDIA graphics driver. The setup used a 1920×1080 display at 100% scaling and a 3840×2160 display at 170% scaling. These observations apply to that desktop.

| Area | Observed result |
| --- | --- |
| Appearance and input | One-, two- and three-logical-pixel borders, mixed-DPI multi-monitor rendering, input transparency, fullscreen visibility and runtime scaling changes worked. |
| Preview | Preview terminated cleanly after the v0.1.3 correction. |
| Live VPN | A monitored corporate VPN connected and disconnected correctly through repeated cycles. Starting the app with that VPN already active worked. An unrelated NordVPN connection did not drive the indicator. |
| Session and power | Lock and unlock worked. Suspend and resume were exercised with the monitored VPN active and inactive. |
| Resources | Resource use remained stable during the maintainer's manual testing. See the [sampled measurements](performance.md). |
| Deployment | Persistent systemd user deployment worked. Automatic startup after reboot was observed with v0.1.3, and the service upgraded cleanly to v0.1.4. |
| v0.1.4 startup | Live VPN state detection worked after the upgrade. The portal registration warning remained present during login. |

Simultaneous live corporate VPN and NordVPN connections, physical monitor hotplug and virtual desktop switching were intentionally untested on the physical desktop.

## Daily use of v0.1.4

The maintainer observed one physical workstation from December 5 through 14, 2026. These observations describe daily use and do not establish a statistically controlled reliability estimate.

- Of 19 process startups, 17 sessions had explicit graceful shutdown records. Those sessions totaled 107.18 wall-clock hours. The longest lasted about 24 hours and 46 minutes. The total excludes the session still running at collection and one earlier session without a shutdown entry. It may include system suspension.
- Of 16 observed VPN connection attempts, 14 completed a connection and disconnection cycle. Two returned to Disconnected without reaching Connected. The VPN spent about seven hours in Connected overall.
- Records for v0.1.4 showed zero unexpected crashes, zero automatic restarts due to failure and zero service failure results.

The [Qt journal messages](troubleshooting.md#desktop-portal-registration-warning-during-login) had no observed functional impact. See the [application resource samples](performance.md#daily-use-of-v014).

## Manual integration checklist

These are procedures for future verification. Use a test profile or obtain permission before interrupting services or connections.

- Connect and disconnect the monitored test VPN and observe the connecting, active and disconnecting states. Try failed activation and startup with the monitored VPN already active.
- Run a second VPN on its own. If the profiles and routes support concurrent connections, connect both and disconnect the monitored VPN while the other stays connected.
- Try preview before setting a UUID, check default and custom appearance, then press Ctrl+C and confirm the border disappears.
- Check normal, maximized and fullscreen windows, panels and screen-edge actions. Click, scroll, drag and resize at the edges and corners. Check keyboard focus, the taskbar, the switcher and the pager.
- Switch virtual desktops and KDE Activities. Hotplug a monitor, change resolution, rotate a display and try mixed fractional scaling. Check corners for seams or doubled color at partial opacity.
- Exercise lock and unlock, suspend and resume, and logout and login. Check systemd crash recovery and recovery after a NetworkManager restart. Correct an invalid UUID configuration and restart the service.
- Sample idle CPU, RSS, PSS and USS with the border visible and hidden, including just after teardown. Verify buffer release and look for steady-state D-Bus or frame traffic. Compare fullscreen direct scanout and compositor and GPU overhead under the same workload.

## Capture a screenshot

1. Use a clean workspace with a neutral background. Hide corporate apps and connection names, browser tabs and accounts, terminals, private files and notifications.
2. From the checkout, run `./build/vpn-border --preview --config config/config.ini.example` for the default amber border. If you installed the app, use its installed executable path in that command. Preview needs no VPN connection. Minimize the terminal before capturing.
3. In KDE Spectacle, take a full-screen capture that includes the four edges of one monitor. Save it as a PNG and inspect it locally at full size for the border and any visible personal details, accounts, hostnames or notifications. Close preview with Ctrl+C in its terminal.
4. Save the reviewed PNG as `docs/vpn-border.png` and check its appearance in the README.
