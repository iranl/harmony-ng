#!/bin/sh
# How the CI run of the commit a push started from ended, for changed_files.sh --docs.
#
#   previous_run.sh <event> <repository> <before>
#
# Asks GitHub (gh, GH_TOKEN with "actions: read") for the push run of ci.yml on <before>. Prints
# its conclusion when it has finished ("success", "failure", "cancelled", ...), its status when it
# has not ("queued", "in_progress", ...), and nothing when there is none (a commit pushed by a
# workflow or with "[skip ci]" starts no run), when gh fails, or when the event is not a push.
# Only "success" lets a docs-only push skip the tests. Always exits 0.
event=${1:-}
repo=${2:-}
before=${3:-}
if [ "$event" != "push" ] || [ -z "$repo" ] || [ -z "$before" ]; then
    exit 0
fi
if ! state=$(gh run list --repo "$repo" --workflow ci.yml --event push --commit "$before" --limit 1 \
    --json status,conclusion --jq '.[0] | if . == null then "" elif .status == "completed" then .conclusion else .status end'); then
    echo "gh run list failed: the CI run of $before is unknown" >&2
    exit 0
fi
[ -z "$state" ] || printf '%s\n' "$state"
exit 0
