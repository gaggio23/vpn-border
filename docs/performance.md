# Performance

## Daily use of v0.1.4

The maintainer recorded these application CPU times on [one workstation during December 5–14, 2026](testing.md#daily-use-of-v014).

| Session wall time | Cumulative CPU time |
| --- | ---: |
| 5 h 5 min | 3.657 s |
| 15 h 35 min | 11.735 s |
| 6 h 2 min | 3.649 s |
| 4 h 39 min | 0.606814 s |

Dividing CPU time by elapsed time gives session averages of approximately 0.0036–0.0209% of one logical CPU. Wall time may include suspension.

The latest process snapshot showed RSS of 51,616 KiB, PSS of 10,476 KiB and zero swap (0 KiB). Private Clean was 196 KiB and Private Dirty was 7,804 KiB, giving USS of 8,000 KiB (7.81 MiB). Separately, systemd reported `MemoryCurrent` of 8,953,856 bytes and `MemoryPeak` of 11,812,864 bytes for the service.

These samples cannot rule out memory leaks or quantify total compositor or GPU overhead.

## Physical desktop compositor samples

The maintainer measured KWin with `pidstat` on Arch Linux x86-64 with KDE Plasma 6 on Wayland, KWin 6.8.3, Qt 6.12.1, LayerShellQt 6.8.3 and the proprietary NVIDIA graphics driver. The machine had 12 logical CPUs, a 1920×1080 display at 100% scaling and a 3840×2160 display at 170% scaling. The enabled border was one logical pixel wide.

| Workload | Border off | Border on |
| --- | ---: | ---: |
| Idle desktop, 60 seconds | 0.70% | 0.30% |
| Continuous mouse movement, 30 seconds, Shake Pointer enabled | 34.77% | 39.53% |
| Continuous mouse movement, 30 seconds, Shake Pointer disabled | 45.23% | 46.98% |

CPU utilization is relative to one logical CPU. In the last comparison, the maintainer used approximately similar manual pointer movements across both monitors. The border-on sample was 1.75 percentage points higher on one logical CPU, equivalent to about 0.15% of the machine's total logical CPU capacity. These are observational A/B samples with uncontrolled variation, so the difference cannot isolate the border's CPU cost. The lower idle reading is consistent with background variability.

## Application samples with mocked VPN state

The v0.1.1 measurements used an optimized normal-mode build on Arch Linux x86-64 with Qt 6.12.1, Plasma/KWin and LayerShellQt 6.8.3, NetworkManager 1.58.1 installed and NVIDIA driver 620.85.02. A private D-Bus mock drove the same process through startup, connection and teardown. Each 20-second sample started after 0.7 seconds of settling. The app made no additional NetworkManager Settings, active-list or active-state reads during those intervals.

| State | RSS (KiB) | PSS (KiB) | USS (KiB) | CPU ticks over 20 s |
| --- | ---: | ---: | ---: | ---: |
| Hidden at startup | 49,228 | 8,748 | 7,100 | 0 |
| Visible on two monitors | 52,024 | 9,789 | 7,112 | 0 |
| Hidden after disconnect | 50,268 | 8,916 | 7,120 | 0 |

A separate Wayland protocol trace recorded for v0.1.1 verified eight overlay surfaces across two outputs, with an empty input region and disabled keyboard interactivity for each. At 50% opacity there was one shared-memory buffer per strip, including at a preferred 1.7× scale. The trace showed no steady-state buffer attachments, and all eight layer roles and buffers were released on disconnect. A mock supplied VPN states without touching the live NetworkManager service.

RSS counts all resident mapped pages, including shared pages. PSS assigns a proportional share of shared pages to the process. USS here is `Private_Clean + Private_Dirty` from `/proc/<pid>/smaps_rollup`. For comparable samples, wait for startup and each transition to settle. For CPU, compare the change in user and system ticks in `/proc/<pid>/stat` over the interval and use `getconf CLK_TCK` to convert ticks to seconds.

## Mixed-scale one-pixel regression

v0.1.2 could enter a feedback loop on KWin 6.8.3. On the physical desktop, the right strip of the 1920×1080 output at 1× bordered a 3840×2160 output at 1.7×. KWin selects the window's target output from its center and snaps layer-shell geometry at the target scale. At the seam it alternated between the two scales. In a reproduction limited to about 0.24 seconds before SIGINT and capped at 256 KiB of trace, the same strip received 214 preferred-scale events alternating between 120 and 204, made 215 commits and received only three configure events. The trace contained 221 buffer allocations over all eight strips. SIGINT did not finish in the 120 ms grace period, so the watchdog killed the preview. [KWin output selection](https://github.com/KDE/kwin/blob/v6.8.3/src/workspace.cpp#L1141), [KWin layer-shell scale handling](https://github.com/KDE/kwin/blob/v6.8.3/src/layershellv1window.cpp#L244)

An isolated virtual KWin session reproduced the same loop. A GDB sample found the main thread in Qt Wayland's shared-memory buffer allocation under scale dispatch in the event loop, explaining the allocation churn and delayed shutdown. The bounded reproduction left long-run memory growth unmeasured. The v0.1.3 fix adds inward transparent padding to keep the strip center farther inside its output and keeps painting out of Qt's synchronous expose callback. [Qt Wayland scale handling](https://github.com/qt/qtbase/blob/v6.12.1/src/plugins/platforms/wayland/qwaylandwindow.cpp), [Qt Wayland backing store](https://github.com/qt/qtbase/blob/v6.12.1/src/plugins/platforms/wayland/qwaylandshmbackingstore.cpp)

The corrected v0.1.3 Release build was sampled on the same live desktop with 1× and 1.7× outputs. The process samples cover four steady seconds after startup. KWin samples cover three seconds before and after each preview and the same four seconds during preview. CPU percentages are relative to one logical CPU. Each preview had eight configure events and eight buffer allocations, no further commits or allocations during the steady interval, and released all eight buffers and surface roles on exit.

| Thickness (logical px) | App CPU | RSS / PSS / USS (KiB) | KWin CPU before / during / after | Signal to clean exit |
| --- | ---: | ---: | ---: | --- |
| 1 | 0.0% | 51,204 / 9,627 / 7,020 | 21.6% / 20.5% / 10.0% | SIGINT, 32 ms |
| 2 | 0.0% | 51,172 / 9,621 / 7,020 | 9.0% / 22.0% / 9.3% | SIGTERM, 64 ms |
| 3 | 0.0% | 51,116 / 9,641 / 7,008 | 17.6% / 10.5% / 9.6% | SIGINT, 64 ms |

RSS, PSS and USS were unchanged between the start and end of each interval. KWin CPU varied with the live workload. The runaway did not recur during the samples. SIGINT and SIGTERM also exited cleanly in about 15 ms when sent during surface creation before the first buffer allocation.

Isolated single-output runs exercised all three thicknesses at 1×, 1.25×, 1.7× and 2×. Isolated mixed-scale runs also exercised all three thicknesses. The steady samples from those virtual runs recorded zero application CPU ticks and 0–0.8% virtual KWin CPU. See the [isolated KWin checks](testing.md#isolated-kwin-checks) to reproduce the mixed-scale test.

## Unmeasured costs

GPU overhead, power consumption and the effect on fullscreen direct scanout remain unmeasured. The strips use shared-memory buffers. KWin 6.8.3 requires DMA-BUF for a direct-scanout candidate and can fall back to compositing its scene if hardware layer assignment fails. Visible strips can therefore affect scanout or compositor work even while the app is idle. Measuring that impact requires an eligible fullscreen workload on the target hardware. [KWin direct scanout and layer fallback](https://github.com/KDE/kwin/blob/v6.8.3/src/compositor.cpp#L425)
