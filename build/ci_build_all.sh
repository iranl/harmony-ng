#!/bin/sh
# ci_build_all.sh - the whole build of a development build (.github/workflows/dev-ota.yml,
# docs/DEV_BUILDS.md): web UI, remote, Hub binaries, the Linux 6.18 system, and an UNSIGNED OTA
# staging (scripts/publish_ota.py without a key). The workflow runs it in a job with no secret
# and a read-only token (it builds untrusted code); the signing job takes only the allow-listed
# files of $DEV_OUT and builds the manifest itself.
#
# Environment (from the workflow's plan job):
#   DEV_VERSION         x.y.z.N  (the base from main and the run number; the tree's VERSION is replaced)
#   HARMONY_BUILD_KIND  nightly | pr | branch
#   HARMONY_BUILD_REF   the pull request number or the branch folder name ("" for nightly)
#   DEV_OUT             an absolute directory for the result
# The Bootlin toolchains must be in build/toolchains and the kernel source tarball in
# ~/kbuild6 (the workflow restores or downloads them, SHA-256 checked); KWORK and RSTAGE: work
# directories (default under build/tmp). release.yml keeps its own jobs (decision D6).
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
cd "$REPO_ROOT"

case "${DEV_VERSION:-}" in
    *[!0-9.]*|""|.*|*.|*..*) echo "[-] DEV_VERSION not usable: ${DEV_VERSION:-}" >&2; exit 1 ;;
esac
[ "$(echo "$DEV_VERSION" | awk -F. '{print NF}')" = 4 ] || { echo "[-] DEV_VERSION must have four fields" >&2; exit 1; }
case "${DEV_OUT:-}" in
    /*) ;;
    *) echo "[-] DEV_OUT must be an absolute directory" >&2; exit 1 ;;
esac
export HARMONY_BUILD_KIND HARMONY_BUILD_REF

# 1. The version everywhere the build reads it (VERSION, harmony_version.h, the web UI, the
# OpenAPI document): the release tool's own sync. package.json and its lock stay as they are, so
# npm ci sees the tree unchanged (no APK is built).
printf '%s\n' "$DEV_VERSION" > VERSION
python3 scripts/bump_version.py --sync
git checkout -- android-app/package.json android-app/package-lock.json android-app/android/app/build.gradle 2>/dev/null || true

# 2. Web UI with the remote screen renderer (WebAssembly), then the new app (/app/), as
# release.yml builds them
tools/remote_render/build.sh --wasm android-app/public/assets
(cd android-app && npm ci && npm run build)
mkdir -p payload/www
cp -rf android-app/dist/* payload/www/
python3 build/gzip_assets.py payload/www
python3 build/build_webui.py --app-only

# 3. Remote and Hub binaries (compile_all.sh syncs the version again from VERSION)
chmod +x build/*.sh
./build/compile_all.sh remote
./build/compile_all.sh all

# 4. The Linux 6.18 system: kernel and root file system images (kernel6/ in the manifest)
./build/compile_all.sh util
# the rescue hub_util runs on stock 2.6.31 Hubs: build it with 2017.05 (uClibc-ng 1.0.24)
LINK=static TOOLCHAIN_VER=2017.05 ./build/compile_all.sh util
./build/build_busybox.sh mips
# the static one: the USB stick kernel (harmony-hub-usb.uImage, a stick system's update) and the
# recovery image need it, as in release.yml
LINK=static ./build/build_busybox.sh mips
./build/build_minimal_dropbear.sh
./build/build_wpa_supplicant.sh
./build/build_bluez_tools.sh
./build/build_e2fsprogs.sh
BUSYBOX="$REPO_ROOT/payload/bin/busybox" WORK="${KWORK:-$REPO_ROOT/build/tmp/kwork}" ./build/build_kernel6.sh
STAGE="${RSTAGE:-$REPO_ROOT/build/tmp/rootfs6}" ./build/build_rootfs6.sh

# 5. The OTA staging, unsigned (no OTA_SIGNING_KEY here: its warning is expected)
env -u OTA_SIGNING_KEY python3 scripts/publish_ota.py --version "$DEV_VERSION"

# 6. The files the signing job takes (it reads nothing else)
mkdir -p "$DEV_OUT/bin/arm" "$DEV_OUT/kernel6"
cp -f build/ota_staging/hub_ota.tar.gz "$DEV_OUT/"
cp -f build/output/platform "$DEV_OUT/platform"
cp -f build/ota_staging/bin/arm/remote_ui.ota.gz "$DEV_OUT/bin/arm/"
# the shared-library remote image (v4-time64 builds: build/compile_all.sh remote/bin/shared)
[ ! -f build/ota_staging/bin/arm/remote_ui-shared.ota.gz ] || cp -f build/ota_staging/bin/arm/remote_ui-shared.ota.gz "$DEV_OUT/bin/arm/"
cp -f build/ota_staging/kernel6/harmony-hub-flash.uImage build/ota_staging/kernel6/harmony-hub-rootfs.sqfs "$DEV_OUT/kernel6/"
# the kernel of a system on a USB stick (update.sh kernel6_stick)
cp -f build/ota_staging/kernel6/harmony-hub-usb.uImage "$DEV_OUT/kernel6/"
# the kernel module packages (docs/KERNEL_PACKAGES.md): the names scripts/publish_dev_ota.py allows
if [ -d build/ota_staging/kernel6/pkg ]; then
    mkdir -p "$DEV_OUT/kernel6/pkg"
    cp -f build/ota_staging/kernel6/pkg/*.tar.gz "$DEV_OUT/kernel6/pkg/"
fi
cp -f build/ota_staging/kernel6/kbuild-id "$DEV_OUT/kernel6/"
ls -lR "$DEV_OUT"
echo "[+] Development build v$DEV_VERSION ready in $DEV_OUT (unsigned)"
