#!/bin/sh
# Does a change need the Linux 6.18 kernel builds (Hub and remote)? Reads the changed paths, one
# per line, on stdin (the list of .github/scripts/changed_files.sh) and
# prints "true" or "false". "true" when a path is a kernel source: the two kernel trees with their
# out-of-tree drivers, U-Boot-NG (build/uboot_ng, built in the same job), the scripts that build
# them, the root file systems and their system tools, the remote's start-up logos (remote/boot-logo,
# in its root file system), flash_image.c (in the Hub's flash init), and the check of the fallback
# modules. Also "true" for an empty list (nothing to compare: build, to be safe).
files=$(cat)
if [ -z "$files" ]; then
    echo "no changed files listed: building the kernels" >&2
    echo true
elif printf '%s\n' "$files" | grep -E '^build/(kernel6|kernel6_remote|uboot_ng)/|^remote/boot-logo/[^/]*[.]rgb565$|^build/build_(kernel6|kernel6_remote|rootfs6|rootfs6_remote|busybox|minimal_dropbear|wpa_supplicant|bluez_tools|e2fsprogs|uboot_ng)\.sh$|^payload/source/flash_image\.[ch]$|^build/check_fallback_modules\.py$' >&2; then
    echo true
else
    echo false
fi
