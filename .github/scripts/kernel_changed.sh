#!/bin/sh
# Does a change need the Linux 6.18 kernel builds (Hub and remote)? Reads the changed paths, one
# per line, on stdin (the full list of .github/scripts/changed_files.sh, not its --docs list) and
# prints "true" or "false". "true" when a path is a kernel source: the two kernel trees with their
# out-of-tree drivers, U-Boot-NG (build/uboot_ng, built in the same job), the scripts that build them, the root file systems, BusyBox and
# dropbear, and the check of the fallback modules. Also "true" for an empty list (nothing to
# compare: build, to be safe).
files=$(cat)
if [ -z "$files" ]; then
    echo "no changed files listed: building the kernels" >&2
    echo true
elif printf '%s\n' "$files" | grep -E '^build/(kernel6|kernel6_remote|uboot_ng)/|^build/build_(kernel6|kernel6_remote|rootfs6|rootfs6_remote|busybox|minimal_dropbear|uboot_ng)\.sh$|^build/check_fallback_modules\.py$' >&2; then
    echo true
else
    echo false
fi
