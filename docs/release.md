# Release and AUR checklist

## Validate the upstream release

1. Review the diff, including the MIT notice and configuration example. On release day replace `unreleased` in the 1.0.0 changelog with the publication date. Commit the reviewed files and push the candidate branch through the normal review process.
2. Run [CTest and the virtual KWin checks](testing.md). Build the [local source archive](installation.md#arch-package-from-a-local-checkout) from the reviewed commit. With devtools and namcap installed, use a fresh directory on a filesystem that permits setuid for the chroot. From the repository root run the following in Bash.

   ```bash
   CHROOT=$(mktemp -d "$HOME/vpn-border-chroot.XXXXXXXX")
   mkarchroot "$CHROOT/root" base-devel
   cd packaging
   makechrootpkg -c -r "$CHROOT" -- --check
   namcap PKGBUILD vpn-border-1.0.0-1-x86_64.pkg.tar.zst
   pacman -Qlp vpn-border-1.0.0-1-x86_64.pkg.tar.zst
   ```

   Check the five [installed files](installation.md#arch-package-from-a-local-checkout) and test installation and removal in a disposable environment. Verify that a pre-existing user configuration survives and the service stays disabled. Keep `networkmanager` even if namcap questions it. Normal mode uses its system D-Bus service without linking libnm. The package uses CMake build type `None` to preserve makepkg compiler and linker flags.
3. On the final upstream commit, require green pinned CI and manually dispatch **Rolling Arch Linux** from Actions on the same ref. Confirm both run SHAs. From a clean checkout of that commit, run `git tag -a v1.0.0 -m 'vpn-border 1.0.0'` then `git push origin refs/tags/v1.0.0`. Wait for tag checks. In GitHub Releases select the existing tag, title the release `vpn-border 1.0.0`, use the changelog notes and publish as stable. Check the publication workflow run.

## Verify the published source

[The AUR template](../packaging/aur/PKGBUILD.in) is incomplete. It targets GitHub's source tarball for tag `v1.0.0`. Do not reuse the local tarball or its checksum. After publication, start in the upstream checkout with the reviewed tag and a fresh source directory. Stop on any failed command or difference.

```bash
set -euo pipefail
work=$(mktemp -d)
mkdir "$work/expected" "$work/proposal"
git archive v1.0.0 | tar -xf - -C "$work/expected"
cp packaging/aur/PKGBUILD.in "$work/proposal/PKGBUILD"
cd "$work/proposal"
export SRCDEST="$PWD"
archive=vpn-border-1.0.0.tar.gz
curl -fL https://github.com/gaggio23/vpn-border/archive/refs/tags/v1.0.0.tar.gz -o "$archive"
tar -tzf "$archive" | cut -d/ -f1 | sort -u
tar -xzf "$archive" -C "$work"
diff -ru --no-dereference "$work/expected" "$work/vpn-border-1.0.0"
sha256sum "$archive"
```

Confirm the sole top-level directory is `vpn-border-1.0.0`. Replace `@VERIFIED_SHA256@` with the printed digest and the draft comment with a public maintainer name and obfuscated contact. Review the recipe against [Arch package guidelines](https://wiki.archlinux.org/title/Arch_package_guidelines). Then run in the proposal directory with the clean chroot path set as above.

```bash
makepkg --verifysource
makechrootpkg -c -r "$CHROOT" -- --check
namcap PKGBUILD vpn-border-1.0.0-1-x86_64.pkg.tar.zst
makepkg --printsrcinfo > .SRCINFO
cat .SRCINFO
```

Inspect the source URL, digest, version, architecture, license and dependencies and repeat the isolated installation and removal checks. Regenerate and review `.SRCINFO` after any metadata edit.

## Submit only after approval

Recheck [official packages](https://archlinux.org/packages/search/json/?name=vpn-border) and the [AUR](https://aur.archlinux.org/rpc/v5/info?arg%5B%5D=vpn-border) for duplicates, including alternate names. Follow the [AUR submission guidelines](https://wiki.archlinux.org/title/AUR_submission_guidelines). Confirm the maintainer's AUR account, SSH key and host fingerprint. Prepare a separate packaging license file named `LICENSE` in the proposal directory after the maintainer chooses the terms. Arch recommends 0BSD for packaging. Keep the upstream MIT license intact.

Only once publication is authorized, clone the AUR repository separately from upstream. From the proposal directory, with `work` still set, run the following for a new, empty repository. Stop if a package already exists.

```bash
git clone ssh://aur@aur.archlinux.org/vpn-border.git "$work/aur"
cp PKGBUILD .SRCINFO LICENSE "$work/aur/"
cd "$work/aur"
git add PKGBUILD .SRCINFO LICENSE
git diff --cached
git commit -m 'Initial submission of vpn-border 1.0.0-1'
git push origin HEAD:master
```

Verify the AUR listing and build from a fresh clone. Never push the upstream checkout, archives, binaries or build logs to the AUR.
