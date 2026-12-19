#!/bin/sh
# The files a CI run checks, one per line, for .github/scripts/code_changed.sh and the kernel check
# of ci.yml. Run from the checkout (the repository root).
#
#   changed_files.sh <event> <before> <previous run>
#
# - pull_request: the checkout is the merge of the pull request into main; its first parent is
#   main, so the list is the whole change.
# - push: the list runs from <before>, the commit main was on before the push, so every commit of
#   the push counts. <previous run> is how the CI run of <before> ended ("success", "failure",
#   "in_progress", ... or empty when unknown). Only after a "success" is there a list: a push on a
#   main that is red, or not checked yet, runs everything, so a docs-only push never turns a red
#   main green.
# Prints nothing when there is no list (no <before>, a <before> that cannot be fetched, git diff
# failing): both checks then run everything. Renames count with their old and new path, so moving
# a file a test reads, or a kernel file, is still seen. Always exits 0: the reason goes to stderr.
event=${1:-}
before=${2:-}
previous=${3:-}

if [ "$event" = "pull_request" ]; then
    base="HEAD^1"
else
    case "$before" in
        ""|0000000000000000000000000000000000000000)
            echo "no commit before the push: no list, everything runs" >&2
            exit 0
            ;;
    esac
    if [ "$previous" != "success" ]; then
        echo "the CI run of $before ended '${previous:-unknown}': no list, everything runs" >&2
        exit 0
    fi
    if ! git cat-file -e "$before^{commit}" 2>/dev/null &&
        ! git fetch --no-tags --depth=1 origin "$before" >/dev/null 2>&1; then
        echo "cannot fetch $before: no list, everything runs" >&2
        exit 0
    fi
    base=$before
fi
if ! files=$(git diff --no-renames --name-only "$base" HEAD); then
    echo "git diff $base HEAD failed: no list, everything runs" >&2
    exit 0
fi
[ -z "$files" ] || printf '%s\n' "$files"
exit 0
