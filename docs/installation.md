# Installation and removal

## Dependencies

Build with a C++20 compiler, CMake 3.24+, Qt 6.8+ (Core, Gui, D-Bus and the Wayland platform plugin), LayerShellQt 6.6+, Wayland client headers and pkg-config. Use Qt and LayerShellQt packages built for each other. The tests also use Qt Test and `dbus-run-session`.

On an up-to-date Arch Linux system, install any missing dependencies with:

```bash
sudo pacman -S --needed base-devel cmake pkgconf qt6-base qt6-wayland layer-shell-qt wayland dbus networkmanager
```

## User-local install

Run from the checkout as your desktop user. Set the prefix at configure time so the user unit and desktop entry point to the installed executable.

```bash
cmake -S . -B build-local -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local" \
  -DVPN_BORDER_SYSTEMD_USER_UNIT_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/systemd/user" \
  -DVPN_BORDER_DESKTOP_ENTRY_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
cmake --build build-local --parallel
cmake --install build-local
"$HOME/.local/bin/vpn-border" --preview
```

This install needs no sudo once the dependencies are present. The example configuration and license are installed under `$HOME/.local/share`. Use the [configuration instructions](../README.md#configuration) to create your settings separately at `${XDG_CONFIG_HOME:-$HOME/.config}/vpn-border/config.ini`.

## Arch package from a local checkout

The [PKGBUILD](../packaging/PKGBUILD) expects a locally generated source archive and skips its checksum for this workflow. The recipe is for building your own package and has no AUR or official package listing. From the root of a reviewed v0.1.4 checkout, archive the committed project files and build as your desktop user. Ignored and uncommitted files are excluded from the archive.

```bash
git archive --format=tar --prefix=vpn-border-0.1.4/ HEAD \
  | gzip -n > packaging/vpn-border-0.1.4.tar.gz
(cd packaging && makepkg -i)
```

`makepkg -i` runs the automated test suites during the build and requests privileges to install the package. The app runs with normal desktop-user privileges. The package installs:

- `/usr/bin/vpn-border`
- `/usr/lib/systemd/user/vpn-border.service`
- `/usr/share/applications/local.vpn_border.desktop`
- `/usr/share/vpn-border/config.ini.example`
- `/usr/share/licenses/vpn-border/LICENSE`

Both installations supply the hidden desktop entry that Qt uses for XDG Desktop Portal registration. `NoDisplay=true` keeps it out of application menus. The [systemd user unit](../README.md#automatic-startup) handles automatic startup.

For a future distributed package, use a version-specific source archive from the published release. Verify that the archive matches the reviewed release commit and has the source directory the recipe expects. Compute its SHA-256 with `sha256sum`, record the verified value in `sha256sums` and run `makepkg --verifysource` before rebuilding the package.

## Uninstall

Disable and stop the unit:

```bash
systemctl --user disable --now vpn-border.service
```

For the Arch package, run `sudo pacman -R vpn-border`. For the user-local install shown above, remove the five installed files:

```bash
rm -- "$HOME/.local/bin/vpn-border" \
  "${XDG_DATA_HOME:-$HOME/.local/share}/systemd/user/vpn-border.service" \
  "${XDG_DATA_HOME:-$HOME/.local/share}/applications/local.vpn_border.desktop" \
  "$HOME/.local/share/vpn-border/config.ini.example" \
  "$HOME/.local/share/licenses/vpn-border/LICENSE"
```

After either removal, run `systemctl --user daemon-reload`. If you no longer need your settings, remove `${XDG_CONFIG_HOME:-$HOME/.config}/vpn-border/config.ini` separately.
