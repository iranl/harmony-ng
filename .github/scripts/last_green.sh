#!/bin/sh
# The newest commit of main that CI checked and found good: what a push to main is compared with
# (.github/scripts/changed_files.sh).
#
#   last_green.sh <event> <repository>
#
# Asks GitHub (gh, GH_TOKEN with "actions: read") for the newest push run of ci.yml on main that
# succeeded and prints its commit. Not the commit main was on before the push: its run may have
# failed, or may never have run (a newer merge replaces the run that waits). Prints nothing when
# there is none, when gh fails, or when the event is not a push. Always exits 0.
event=${1:-}
repo=${2:-}
if [ "$event" != "push" ] || [ -z "$repo" ]; then
    exit 0
fi
if ! commit=$(gh run list --repo "$repo" --workflow ci.yml --event push --branch main --status success --limit 1 \
    --json headSha --jq '.[0].headSha // ""'); then
    echo "gh run list failed: the last commit CI checked is unknown" >&2
    exit 0
fi
[ -z "$commit" ] || printf '%s\n' "$commit"
exit 0
