# vpn-border

vpn-border draws a click-through amber border around each monitor while a selected NetworkManager VPN is connecting, connected or disconnecting.

[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Platform: Plasma Wayland](https://img.shields.io/badge/platform-Plasma%20Wayland-blue.svg)](#supported-environment)
[![CI](https://github.com/gaggio23/vpn-border/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/gaggio23/vpn-border/actions/workflows/ci.yml)

Version 1.0.0 keeps the v0.1.4 configuration format and behavior.

![Amber vpn-border preview around a monitor](docs/vpn-border.png)

## Why use it?

The border gives you a visible cue about a VPN across monitors and fullscreen windows. It follows one configured profile by UUID. You can customize the color, width and opacity, and try the appearance in preview mode without connecting to a VPN.

vpn-border is a visual indicator. Network traffic continues independently of the border. The app provides no kill switch, network isolation or security enforcement, and the border cannot tell you whether your traffic is private or secure.

## Supported environment

Supported and validated on Arch Linux x86-64 with KDE Plasma 6, KWin on Wayland and NetworkManager. Your VPN must appear in NetworkManager as a profile of type `vpn`. The app runs as your desktop user. See the [physical desktop validation](docs/testing.md#physical-desktop-validation) for the tested setup and scenarios.

## Quick start

With the [build dependencies](docs/installation.md#dependencies) installed, run from a Plasma Wayland terminal in the checkout:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
./build/vpn-border --preview
```

Press Ctrl+C to close the preview. With no configuration file, preview uses the default appearance.

## Installation

The [user-local install](docs/installation.md#user-local-install) puts the executable in `~/.local/bin` and requires no sudo. For a system-wide Arch Linux installation, the [local-checkout PKGBUILD](docs/installation.md#arch-package-from-a-local-checkout) builds a package you can install with pacman. See [migration](docs/installation.md#migration-to-the-arch-package) before switching from a user-local install.

## Configuration

Create your configuration from the example and look up the profile UUID:

```bash
config_dir="${XDG_CONFIG_HOME:-$HOME/.config}/vpn-border"
mkdir -p "$config_dir"
cp --update=none config/config.ini.example "$config_dir/config.ini"
nmcli -f NAME,UUID,TYPE connection show
${EDITOR:-vi} "$config_dir/config.ini"
```

Replace the all-zero placeholder with the UUID from the row of type `vpn` you want to monitor. Keep your configuration and the `nmcli` output private.

| Setting | Accepted values | Default |
| --- | --- | --- |
| `[vpn] uuid` | Nonzero UUID, case-insensitive | Required in normal mode |
| `[border] color` | Six-digit RGB hex with a leading `#` | `#FFB74D` |
| `[border] thickness` | Integer from 1 to 64 logical pixels, clamped to fit small outputs | `3` |
| `[border] opacity` | Decimal from 1/255 to 1. Use `0.004` or higher. | `1.0` |

Run `vpn-border` to check normal operation, or `./build/vpn-border` from the checkout. Use `--config /path/to/config.ini` to load a different file. Restart the app after editing the file.

## Automatic startup

After installing and configuring the app, enable its systemd user unit from your Plasma Wayland session:

```bash
systemctl --user daemon-reload
systemctl --user enable --now vpn-border.service
```

After a configuration edit, run `systemctl --user restart vpn-border.service`. See [troubleshooting](docs/troubleshooting.md) for status and log commands.

## Performance

Monitoring is event-driven in steady state, and the app releases its border windows and buffers when hidden. During [daily use of v0.1.4](docs/testing.md#daily-use-of-v014), the maintainer recorded 107.18 hours across 17 completed sessions with no recorded crashes. KWin CPU varied across desktop workloads. See the [measurements and their limits](docs/performance.md).

## Known limitations

- X11 is unsupported. Other compositors and distributions are unvalidated, and Wayland requires the layer-shell protocol.
- VPNs managed outside NetworkManager and profiles of other types, including native WireGuard profiles, do not drive the border.
- If VPN state remains unresolved for five seconds, the app shows the border. KWin controls whether overlays are visible over other surfaces, including the lock screen.

## Technical documentation

- [Architecture](docs/architecture.md)
- [Performance measurements](docs/performance.md)
- [Testing and physical validation](docs/testing.md)
- [Troubleshooting](docs/troubleshooting.md)

## Uninstallation

Run `systemctl --user disable --now vpn-border.service`, then follow the [removal steps for your install](docs/installation.md#uninstall). You can keep or separately delete your local configuration.

## License

[MIT](LICENSE).
