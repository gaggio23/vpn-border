# Installation and removal

## Dependencies

Build with a C++20 compiler, CMake 3.24+, Qt 6.8+ (Core, Gui, D-Bus and the Wayland platform plugin), LayerShellQt 6.6+, Wayland client headers and pkg-config. Use Qt and LayerShellQt packages built for each other. The tests also use Qt Test and `dbus-run-session`.

On an up-to-date Arch Linux system, install any missing dependencies with:

```bash
sudo pacman -S --needed base-devel cmake qt6-base layer-shell-qt wayland dbus networkmanager
```

On current Arch, `base-devel` includes pkgconf and `qt6-base` provides Qt Test and the Wayland client platform plugin. The supported desktop is [Plasma 6 on KWin Wayland](../README.md#supported-environment).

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

The [PKGBUILD](../packaging/PKGBUILD) expects a locally generated source archive and skips its checksum for this workflow. Use this recipe only for your own trusted checkout. From the root of a clean, reviewed 1.0.0 checkout, archive the committed project files and build as your desktop user. Ignored and uncommitted files are excluded from the archive.

```bash
git archive --format=tar --prefix=vpn-border-1.0.0/ HEAD \
  | gzip -n > packaging/vpn-border-1.0.0.tar.gz
(cd packaging && makepkg --cleanbuild --check)
```

This runs all CTest suites. For a fresh install, run `sudo pacman -U packaging/vpn-border-1.0.0-1-x86_64.pkg.tar.zst` with the default package destination and compression. For an existing installation, follow the migration steps below. The app runs with normal desktop-user privileges. The package installs:

- `/usr/bin/vpn-border`
- `/usr/lib/systemd/user/vpn-border.service`
- `/usr/share/applications/local.vpn_border.desktop`
- `/usr/share/vpn-border/config.ini.example`
- `/usr/share/licenses/vpn-border/LICENSE`

Both installations supply the hidden desktop entry that Qt uses for XDG Desktop Portal registration. `NoDisplay=true` keeps it out of application menus. The [systemd user unit](../README.md#automatic-startup) handles automatic startup.

Installation leaves the service disabled on a fresh machine and installs only an example under `/usr/share`. For a new configuration, follow the [README](../README.md#configuration) using `/usr/share/vpn-border/config.ini.example` as the copy source. See the [release checklist](release.md) for the separate AUR proposal.

## Migration to the Arch package

Build and verify the package before interrupting the old instance. The same procedure applies to a reviewed AUR build after publication. Keep `${XDG_CONFIG_HOME:-$HOME/.config}/vpn-border/config.ini` unchanged. The v0.1.4 settings work as-is. Check `systemctl --user cat vpn-border.service`, `type -a vpn-border` and `pacman -Q vpn-border` first. Note whether the unit is enabled and running.

1. For a pacman-managed installation, upgrade in place with `sudo pacman -U ./vpn-border-1.0.0-1-x86_64.pkg.tar.zst` from the package directory. The local and proposed AUR builds share the same package name. Skip step 2.
2. For the user-local install above, follow the [user-local uninstall commands](#uninstall) including disabling the old unit. Close any foreground instance. Remove only the listed files that belong to that install, since local files can shadow the packaged ones. Then run the same `sudo pacman -U` command as in step 1.
3. Run `hash -r` and `systemctl --user daemon-reload`. Check `command -v vpn-border` and `systemctl --user show -p FragmentPath -p ExecStart vpn-border.service` for the packaged paths above. Review any custom overrides.
4. Restore the previous startup preference. If previously enabled, run `systemctl --user enable vpn-border.service`. If previously running, run `systemctl --user restart vpn-border.service` and check `systemctl --user status vpn-border.service`. Otherwise leave it stopped. Verify the installed version with `pacman -Q vpn-border`.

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
