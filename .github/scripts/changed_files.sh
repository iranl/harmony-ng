#!/bin/sh
# The files a CI run checks, one per line. Run from the checkout (the repository root).
#
#   changed_files.sh <event> <before>                     the list for the kernel check of ci.yml
#   changed_files.sh --docs <event> <before> <previous>   the list for the docs-only skip
#                                                         (.github/scripts/code_changed.sh)
#
# - pull_request: the checkout is the merge of the pull request into main; its first parent is
#   main, so the list is the whole change.
# - push: the list runs from <before>, the commit main was on before the push, so every commit of
#   the push counts, whatever its CI run did.
# - --docs: on a push, <previous> is how the CI run of <before> ended ("success", "failure",
#   "in_progress", ... or empty when unknown; .github/scripts/previous_run.sh). Only after a
#   "success" is there a list: a push on a main that is red, or not checked yet, runs the tests,
#   so a docs-only push never turns failed tests or builds on main green. The kernel check does
#   not wait for this: whether a push touched the kernel is in its own commits (so a failed
#   kernel build shows on its own commit only, as it did before).
# Prints nothing when there is no list (no <before>, a <before> that is not a commit id or cannot
# be fetched, git diff failing): the checks then run everything. Renames count with their old and
# new path, so moving a file a test reads, or a kernel file, is still seen. Always exits 0: the
# reason goes to stderr.
docs=false
if [ "${1:-}" = "--docs" ]; then
    docs=true
    shift
fi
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
        *[!0-9a-f]*)
            # never handed to git: a value that starts with "-" would be read as an option
            echo "the commit before the push is not a commit id: no list, everything runs" >&2
            exit 0
            ;;
    esac
    if [ "$docs" = true ] && [ "$previous" != "success" ]; then
        echo "the CI run of $before ended '${previous:-unknown}': no list, the tests run" >&2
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
