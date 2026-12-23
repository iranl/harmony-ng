# Vendored sources

Third-party sources the firmware build needs, kept in the repository so that a build and the
test suite never download them. Each one is the upstream publication, unchanged.

## BearSSL

| | |
|---|---|
| Folder | `build/vendor/bearssl/` |
| Upstream | https://bearssl.org/git/BearSSL |
| Commit | `7bea48e5e850ab4cafbe68d3765cdaba13a86d6f` (2026-04-06) |
| Git tree of that commit | `a8f933a27b14eaf3a348fe9b294bf4262dbb216c` |
| Licence | MIT (`bearssl/LICENSE.txt`) |

The folder is `git archive` of that commit: every file, mode and line ending as upstream has it
(`.gitattributes` turns off line ending conversion for it). `tests/test_build_downloads.sh`
checks that its git tree is the tree above. `build/fetch_bearssl.sh` copies it into
`build/tmp/bearssl` for the builds; `BEARSSL_FETCH=1` clones upstream instead.

The commit is part of the plugin ABI (see `build/fetch_bearssl.sh`). To move to another commit:

```bash
git clone https://bearssl.org/git/BearSSL /tmp/bearssl
git -C /tmp/bearssl rev-parse <commit>^{tree}     # the new tree id
rm -rf build/vendor/bearssl && mkdir build/vendor/bearssl
git -C /tmp/bearssl archive <commit> | tar -x -C build/vendor/bearssl
git add -f build/vendor/bearssl                   # -f: BearSSL's own .gitignore hides build/.do_not_remove
```

then change `BEARSSL_COMMIT` and `BEARSSL_TREE` in `build/fetch_bearssl.sh`, the SONAME in
`build/compile_all.sh`, and the table above.

## BusyBox

| | |
|---|---|
| File | `build/vendor/busybox-1.36.1.tar.bz2` (2,525,473 bytes) |
| Upstream | `busybox-1.36.1.tar.bz2` from https://busybox.net/downloads/ |
| SHA-256 | `b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314` (busybox.net's `.sha256` file) |
| Licence | GPL version 2 (`LICENSE` inside the tarball) |

The release tarball as published. `build/build_busybox.sh` checks its SHA-256 and builds the
Hub (MIPS) and remote (ARM) BusyBox from it; `BUSYBOX_FETCH=1` downloads it into `build/tmp`
instead. The firmware ships BusyBox binaries built from it, so this tarball is also the
corresponding source the GPL asks for.

To move to another release: download the tarball and its `.sha256` from
https://busybox.net/downloads/, check the hash (`sha256sum -c`), replace the file here, and change
`BB_VER` and `BB_SHA256` in `build/build_busybox.sh`, the file name in
`tests/test_build_downloads.sh` and the table above.

## U-Boot (U-Boot-NG)

| | |
|---|---|
| Upstream | U-Boot `v2026.10`, commit `5508406582f6f7120dce0c4b3059819a41788db2`, from https://source.denx.de/u-boot/u-boot.git (mirror: https://github.com/u-boot/u-boot.git) |
| Changes | `build/uboot_ng/patches` (applied in order) |
| Licence | GPL-2.0+ (`Licenses/` in the U-Boot tree) |

Not kept here: `build/build_uboot_ng.sh` clones that commit (checks it), applies the patches and
builds `u-boot-ng-hub.uImage`, the USB recovery boot loader the release ships. The upstream
commit and the patches together are the corresponding source the GPL asks for.

## Theme fonts and icons

| | |
|---|---|
| Folder | `build/vendor/theme-sources/` (115 files, about 1 MB) |
| Upstream | the URLs in `tools/remote_render/icon_sets.json`, all on https://cdn.jsdelivr.net/npm/ |
| Packages | `@phosphor-icons/core@2.1.1` (regular, bold, duotone), `@tabler/icons@3.50.0` (outline), `simple-icons@16.36.0`, `inter-font@3.19.0` (Inter Medium and SemiBold TTF) |
| Licences | Phosphor MIT, Tabler MIT, Simple Icons CC0-1.0 (the logos stay trademarks of their owners), Inter OFL-1.1: each package's licence file is in the folder |
| Checksums | `theme-sources/SHA256SUMS` |

Only the files the themes in `remote/themes` use, each at `<host>/<path>` of its URL, as
the CDN serves it (`.gitattributes` turns off line ending conversion: Phosphor's `LICENSE` has
CRLF lines). `tools/remote_render/build_theme.py` reads them from here and never downloads; a
CI build failed on a TLS handshake timeout with the CDN (2026-11-29). The licence texts go into
each theme package's `LICENSES.md`. `tests/test_build_theme_cache.py` checks the checksums and
that every file the themes need is here.

When a theme uses a new icon or a source moves to another version:

```bash
THEME_FETCH=1 python3 tools/remote_render/build_theme.py     # downloads what is not here
python3 tests/test_build_theme_cache.py                       # names the missing files
```

then download each missing URL to `build/vendor/theme-sources/<host>/<path>` (`curl -fsSL -o`),
regenerate the checksums (`cd build/vendor/theme-sources && find . -type f ! -name SHA256SUMS |
sed 's|^\./||' | LC_ALL=C sort | xargs sha256sum > SHA256SUMS`), and remove the files no theme
uses any more.
