#!/bin/sh
# tests/suite_groups.sh: every firmware test file runs in exactly one CI group, the groups follow
# the times in tests/suite.d/times.txt, and the CI matrix runs every group.
set -u
TESTS="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$TESTS/.." && pwd)"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
fail=0
ok() { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; fail=1; }
echo "CI suite groups"

# 1. The real files: each group count splits them without a gap or a double
all=$(for f in "$TESTS"/suite.d/*.sh; do n=$(basename "$f" .sh); case "$n" in *host-tools*) ;; *) echo "$n" ;; esac; done | LC_ALL=C sort)
for n in 1 2 3 4 5 6 7 8; do
    got=$(g=1; while [ "$g" -le "$n" ]; do sh "$TESTS/suite_groups.sh" "$n" "$g" || echo "ERROR group $g"; g=$((g + 1)); done | LC_ALL=C sort)
    if [ "$got" = "$all" ]; then ok "$n groups run every file once"; else bad "$n groups: the groups do not add up to the files"; fi
done

# 2. times.txt names existing files of the suite, once each, with whole seconds
listed=$(grep -v '^#' "$TESTS/suite.d/times.txt" | grep -v '^[[:space:]]*$')
if printf '%s\n' "$listed" | awk 'NF != 2 || $2 !~ /^[0-9]+$/ { bad = 1 } END { exit bad }'; then ok "times.txt: a name and whole seconds per line"; else bad "times.txt: a line is not <name> <seconds>"; fi
dups=$(printf '%s\n' "$listed" | awk '{ print $1 }' | LC_ALL=C sort | uniq -d)
if [ -z "$dups" ]; then ok "times.txt: no file twice"; else bad "times.txt: twice: $dups"; fi
stale=$(printf '%s\n' "$listed" | awk '{ print $1 }' | while read -r name; do
    case "$name" in *host-tools*) echo "$name"; continue ;; esac
    [ -f "$TESTS/suite.d/$name.sh" ] || echo "$name"
done)
if [ -z "$stale" ]; then ok "times.txt: every name is a firmware test file"; else bad "times.txt: no such firmware test file: $stale"; fi

# 3. ci.yml runs groups 1 to SUITE_GROUPS, and SUITE_GROUPS is the count of the matrix
ci="$ROOT/.github/workflows/ci.yml"
matrix=$(sed -n 's/^ *group: *\[\(.*\)\] *$/\1/p' "$ci" | tr -d ' ')
count=$(sed -n 's/^ *SUITE_GROUPS: *\([0-9][0-9]*\) *$/\1/p' "$ci")
want=$(i=1; while [ "$i" -le "${count:-0}" ]; do printf '%s' "$i"; [ "$i" -lt "$count" ] && printf ','; i=$((i + 1)); done)
if [ -n "$count" ] && [ "$matrix" = "$want" ]; then ok "ci.yml: matrix $matrix and SUITE_GROUPS $count agree"; else bad "ci.yml: matrix '$matrix' and SUITE_GROUPS '$count' do not agree"; fi
# each machine runs its own group: SUITE_GROUP is the matrix value, once
# shellcheck disable=SC2016 # the ${{ }} is GitHub's, matched as text
own=$(grep -c '^ *SUITE_GROUP: *\${{ *matrix\.group *}} *$' "$ci"); any=$(grep -c '^ *SUITE_GROUP:' "$ci")
if [ "$own" -eq 1 ] && [ "$any" -eq 1 ]; then ok "ci.yml: SUITE_GROUP is the group of the matrix"; else bad "ci.yml: SUITE_GROUP is not \${{ matrix.group }} ($own of $any lines)"; fi

# 4. The dealing itself, in a scratch tree: longest first to the emptiest group, 60 s without a
# time, host-tools files left out, names in order within a group
mkdir -p "$work/tests/suite.d"
cp "$TESTS/suite_groups.sh" "$work/tests/"
for n in 10-a 20-b 30-c 40-d 50-e 60-f-host-tools; do : > "$work/tests/suite.d/$n.sh"; done
printf '%s\n' "# comment" "10-a 100" "20-b 70" "30-c 50" "40-d 50" "" > "$work/tests/suite.d/times.txt"
# order 10-a 100, 20-b 70, 50-e 60 (no time), 30-c 50, 40-d 50; two groups:
# 10-a -> 1 (100), 20-b -> 2 (70), 50-e -> 2 (130), 30-c -> 1 (150), 40-d -> 2 (180)
g1=$(sh "$work/tests/suite_groups.sh" 2 1 | tr '\n' ' ')
g2=$(sh "$work/tests/suite_groups.sh" 2 2 | tr '\n' ' ')
if [ "$g1" = "10-a 30-c " ] && [ "$g2" = "20-b 40-d 50-e " ]; then ok "longest first, to the group with the least"; else bad "dealt '$g1' / '$g2'"; fi
g3=$(sh "$work/tests/suite_groups.sh" 6 6 | tr '\n' ' ')
if [ -z "$g3" ]; then ok "more groups than files: the last ones are empty"; else bad "group 6 of 6 got '$g3'"; fi
for args in "" "2" "0 1" "2 0" "2 3" "x 1" "2 01"; do
    # shellcheck disable=SC2086
    if sh "$work/tests/suite_groups.sh" $args >/dev/null 2>&1; then bad "suite_groups.sh $args accepted"; else ok "suite_groups.sh '$args' refused"; fi
done

# 5. tests/run_mock_suite.sh runs the files of its group and no other, refuses SUITE_GROUP without
# SUITE_GROUPS, a group without files, and a failing suite_groups.sh (scratch tree, stand-in files)
mkdir -p "$work/run/tests/suite.d" "$work/run/tests/mock_hardware" "$work/bin"
cp "$TESTS/run_mock_suite.sh" "$TESTS/suite_groups.sh" "$work/run/tests/"
echo 'int mock_hardware_stand_in;' > "$work/run/tests/mock_hardware/mock_hardware.c"
for n in 10-a 10-ab 20-b 30-c 40-host-tools; do echo "echo $n >> \"\$BUILD_DIR/ran.txt\"" > "$work/run/tests/suite.d/$n.sh"; done
printf '%s\n' "10-a 30" "10-ab 20" "20-b 10" "30-c 5" > "$work/run/tests/suite.d/times.txt"
ran="$work/run/build/tmp/test_host/ran.txt"
# 10-a -> 1 (30), 10-ab -> 2 (20), 20-b -> 2 (30), 30-c -> 1 (35)
rm -f "$ran"; SUITE_GROUP=1 SUITE_GROUPS=2 bash "$work/run/tests/run_mock_suite.sh" >/dev/null 2>&1; rc1=$?; r1=$(tr '\n' ' ' < "$ran" 2>/dev/null)
rm -f "$ran"; SUITE_GROUP=2 SUITE_GROUPS=2 bash "$work/run/tests/run_mock_suite.sh" >/dev/null 2>&1; rc2=$?; r2=$(tr '\n' ' ' < "$ran" 2>/dev/null)
if [ "$rc1" -eq 0 ] && [ "$rc2" -eq 0 ] && [ "$r1" = "10-a 30-c " ] && [ "$r2" = "10-ab 20-b " ]; then ok "run_mock_suite.sh runs the files of its group"; else bad "run_mock_suite.sh ran '$r1' ($rc1) / '$r2' ($rc2)"; fi
rm -f "$ran"; env -u SUITE_GROUP -u SUITE_GROUPS bash "$work/run/tests/run_mock_suite.sh" >/dev/null 2>&1; rc=$?; r=$(tr '\n' ' ' < "$ran" 2>/dev/null)
if [ "$rc" -eq 0 ] && [ "$r" = "10-a 10-ab 20-b 30-c " ]; then ok "run_mock_suite.sh without a group runs every file"; else bad "run_mock_suite.sh without a group ran '$r' ($rc)"; fi
for pair in "1:" ":2" "3:2" "0:2" "1:x"; do
    if SUITE_GROUP=${pair%%:*} SUITE_GROUPS=${pair##*:} bash "$work/run/tests/run_mock_suite.sh" >/dev/null 2>&1; then bad "run_mock_suite.sh SUITE_GROUP='${pair%%:*}' SUITE_GROUPS='${pair##*:}' accepted"; else ok "run_mock_suite.sh SUITE_GROUP='${pair%%:*}' SUITE_GROUPS='${pair##*:}' refused"; fi
done
if SUITE_GROUP=5 SUITE_GROUPS=5 bash "$work/run/tests/run_mock_suite.sh" >/dev/null 2>&1; then bad "run_mock_suite.sh passed a group without files"; else ok "run_mock_suite.sh refuses a group without files"; fi
printf '#!/bin/sh\nexit 1\n' > "$work/bin/awk"; chmod +x "$work/bin/awk"
if PATH="$work/bin:$PATH" SUITE_GROUP=1 SUITE_GROUPS=2 bash "$work/run/tests/run_mock_suite.sh" >/dev/null 2>&1; then bad "run_mock_suite.sh passed although suite_groups.sh failed"; else ok "run_mock_suite.sh stops when suite_groups.sh fails"; fi

[ "$fail" -eq 0 ] && echo "test_suite_groups: all checks passed"
exit "$fail"
