#!/bin/bash
set -euo pipefail

# "gcc ... && ./test" does not stop the suite when gcc fails: under set -e only the last command
# of an && list counts, so a test that no longer compiled was skipped and the suite still passed.
# -Werror=implicit-function-declaration: a call without a prototype (a missing #include) is an
# error on gcc 14 and newer, only a warning on older gcc; make it an error on every compiler.
build_test() { gcc -Werror=implicit-function-declaration "$@" || { echo "[-] A test did not compile (gcc error above)"; exit 1; }; }

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$REPO_ROOT/build/tmp/test_host"

mkdir -p "$BUILD_DIR"

echo "==========================================================="
echo "  Harmony Automated Full-Stack User-Space Test Suite       "
echo "==========================================================="

# 1. Compile Mock Hardware Interceptor Shared Library
echo "[-] Compiling libmock_hardware.so..."
gcc -Wall -O2 -fPIC -shared \
    "$SCRIPT_DIR/mock_hardware/mock_hardware.c" \
    -ldl -o "$BUILD_DIR/libmock_hardware.so"

# SUITE_SANITIZE=1: only the C tests, each under AddressSanitizer and UndefinedBehaviorSanitizer
[ "${SUITE_SANITIZE:-}" != 1 ] || . "$SCRIPT_DIR/sanitize.sh"

# 2. The tests, in group files sourced in name order (tests/suite.d/*.sh). A new group adds a
# file there instead of a line here, so branches do not touch this script.
# Parts named *host-tools* test the host tools and run in tests/run_host_tools.sh instead.
# SUITE_GROUP=<g> with SUITE_GROUPS=<n> runs group g of n (CI runs the groups on separate machines
# at the same time); without them every file runs. tests/suite_groups.sh picks a group's files by
# their times in tests/suite.d/times.txt, so the groups take about as long as each other.
SUITE_GROUP="${SUITE_GROUP:-}"
SUITE_GROUPS="${SUITE_GROUPS:-}"
group_files=""
if [ -n "$SUITE_GROUP" ] || [ -n "$SUITE_GROUPS" ]; then
    case "$SUITE_GROUPS:$SUITE_GROUP" in
        *[!0-9:]*|:*|*:|0*|*:0*) echo "[-] SUITE_GROUP and SUITE_GROUPS go together, as numbers from 1 (or both unset for all)"; exit 1 ;;
    esac
    [ "$SUITE_GROUP" -le "$SUITE_GROUPS" ] || { echo "[-] SUITE_GROUP $SUITE_GROUP is past SUITE_GROUPS $SUITE_GROUPS"; exit 1; }
    group_files=$(sh "$SCRIPT_DIR/suite_groups.sh" "$SUITE_GROUPS" "$SUITE_GROUP")
    # a group without files would pass with no test run
    [ -n "$group_files" ] || { echo "[-] group $SUITE_GROUP of $SUITE_GROUPS has no test files"; exit 1; }
fi
parts_run=0
for suite_part in "$SCRIPT_DIR"/suite.d/*.sh; do
    [ -e "$suite_part" ] || continue
    part_name=$(basename "$suite_part" .sh)
    case "$part_name" in *host-tools*) continue ;; esac
    case "$part_name" in
        [0-9][0-9]-*) ;;
        *) echo "[-] tests/suite.d/$part_name.sh: a test group file name starts with two digits"; exit 1 ;;
    esac
    if [ -n "$SUITE_GROUP" ] && ! printf '%s\n' "$group_files" | grep -qxF -- "$part_name"; then
        continue
    fi
    echo "[-] Test group $part_name"
    parts_run=$((parts_run + 1))
    . "$suite_part"
done
if [ -n "$SUITE_GROUP" ] && [ "$parts_run" -ne "$(printf '%s\n' "$group_files" | wc -l)" ]; then
    echo "[-] group $SUITE_GROUP of $SUITE_GROUPS: $parts_run test files ran, not the ones tests/suite_groups.sh names"; exit 1
fi

echo "==========================================================="
if [ -n "$SUITE_GROUP" ]; then
    echo "  GROUP $SUITE_GROUP OF $SUITE_GROUPS: ALL TESTS COMPLETED WITH 100% PASS"
else
    echo "  ALL MOCKING & AUTOMATED TESTS COMPLETED WITH 100% PASS   "
fi
echo "==========================================================="
