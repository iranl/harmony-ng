#!/bin/sh
# Which test group files of tests/suite.d one CI group runs.
#
#   tests/suite_groups.sh <groups> <group>
#
# Prints the names (without .sh) of the files group <group> of <groups> runs, in name order, one
# per line. Every file that tests/run_mock_suite.sh runs (all but *host-tools*) is in exactly one
# group. The files are dealt by their times in tests/suite.d/times.txt: longest first, each to the
# group with the least seconds so far (the first such group on a tie), so the groups end about the
# same length. A file without a time counts as 60 s. The same files and times always give the same
# groups, so the CI machines agree without talking to each other.
set -eu
groups=${1:?usage: suite_groups.sh <groups> <group>}
group=${2:?usage: suite_groups.sh <groups> <group>}
case "$groups" in ''|*[!0-9]*|0*) echo "suite_groups.sh: <groups> must be a number from 1" >&2; exit 2 ;; esac
case "$group" in ''|*[!0-9]*|0*) echo "suite_groups.sh: <group> must be a number from 1" >&2; exit 2 ;; esac
[ "$group" -le "$groups" ] || { echo "suite_groups.sh: group $group of $groups" >&2; exit 2; }

dir="$(cd "$(dirname "$0")" && pwd)/suite.d"
for f in "$dir"/*.sh; do
    [ -e "$f" ] || continue
    name=$(basename "$f" .sh)
    case "$name" in *host-tools*) continue ;; esac
    printf '%s\n' "$name"
done | LC_ALL=C sort | LC_ALL=C awk -v times="$dir/times.txt" -v groups="$groups" -v group="$group" '
    BEGIN {
        while ((getline line < times) > 0) {
            if (line ~ /^#/ || line ~ /^[ \t]*$/) continue
            split(line, f, " ")
            secs[f[1]] = f[2] + 0
        }
    }
    { n++; name[n] = $0; t[n] = ($0 in secs) ? secs[$0] : 60 }
    END {
        # longest first, then by name: a selection sort keeps this plain awk
        for (i = 1; i <= n; i++) order[i] = i
        for (i = 1; i <= n; i++)
            for (j = i + 1; j <= n; j++) {
                a = order[i]; b = order[j]
                if (t[b] > t[a] || (t[b] == t[a] && name[b] < name[a])) { order[i] = b; order[j] = a }
            }
        for (g = 1; g <= groups; g++) load[g] = 0
        for (i = 1; i <= n; i++) {
            k = order[i]; best = 1
            for (g = 2; g <= groups; g++) if (load[g] < load[best]) best = g
            load[best] += t[k]
            if (best == group) mine[k] = 1
        }
        # the names came in sorted, so this prints the group in name order; awk is the last
        # command of the pipe, so a failure of awk is the exit status of this script
        for (i = 1; i <= n; i++) if (i in mine) print name[i]
    }'
