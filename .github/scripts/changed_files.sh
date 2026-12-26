#!/bin/sh
# The files a CI run checks, one per line. Run from the checkout (the repository root).
#
#   changed_files.sh <event> <base>
#
# - pull_request: the checkout is the merge of the pull request into main; its first parent is
#   main, so the list is the whole change.
# - push: the list runs from <base>, the last commit of main that CI found good
#   (.github/scripts/last_green.sh), so it also has the files of every merge since then whose run
#   failed or was replaced by a newer one: a docs-only push never turns failed tests on main
#   green, and a kernel change is built until a run with it has passed.
# Prints nothing when there is no list (no <base>, a <base> that is not a commit id or cannot
# be fetched, git diff failing): the checks then run everything. Renames count with their old and
# new path, so moving a file a test reads, or a kernel file, is still seen. Always exits 0: the
# reason goes to stderr. A name with other letters than ASCII is printed as it is, not quoted.
event=${1:-}
base=${2:-}

if [ "$event" = "pull_request" ]; then
    base="HEAD^1"
else
    case "$base" in
        "")
            echo "no commit to compare with: no list, everything runs" >&2
            exit 0
            ;;
        *[!0-9a-f]*)
            # never handed to git: a value that starts with "-" would be read as an option
            echo "the commit to compare with is not a commit id: no list, everything runs" >&2
            exit 0
            ;;
    esac
    if ! git cat-file -e "$base^{commit}" 2>/dev/null &&
        ! git fetch --no-tags --depth=1 origin "$base" >/dev/null 2>&1; then
        echo "cannot fetch $base: no list, everything runs" >&2
        exit 0
    fi
fi
if ! files=$(git -c core.quotePath=false diff --no-renames --name-only "$base" HEAD); then
    echo "git diff $base HEAD failed: no list, everything runs" >&2
    exit 0
fi
[ -z "$files" ] || printf '%s\n' "$files"
exit 0
