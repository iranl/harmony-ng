#!/bin/sh
# Did CI pass on the commit that release.yml releases (HEAD of the checkout, with its history)?
#
#   release_ci.sh <repository> [anyway]
#
# Asks GitHub (gh, GH_TOKEN with "actions: read") for the push runs of each check workflow on main.
# ci.yml runs for every push: its run must be the one of this commit. The others run only for some
# paths: their newest run up to this commit counts, so that a red run does not go unseen behind a
# later commit that did not start the workflow. That run must have succeeded: one that still runs,
# was cancelled (replaced by a newer merge) or is not known stops the release too.
# Prints one line per workflow. Exits 1 when one is not green; with "true" as the second argument
# (the switch "release_anyway" of the form) it only warns.
repo=${1:?usage: release_ci.sh <repository> [anyway]}
anyway=${2:-false}
head=$(git rev-parse HEAD) || exit 1
red=0

for workflow in ci app-ui app-rust app-mcp c-checks host-tools installer installer-app; do
    runs=$(gh run list --repo "$repo" --workflow "$workflow.yml" --event push --branch main --limit 50 \
        --json headSha,status,conclusion,url \
        --jq '.[] | "\(.headSha) \(if .status == "completed" then .conclusion else "still runs" end | gsub(" "; "_")) \(.url)"') ||
        runs=""
    result=unknown
    where="no run of it on main found for this commit"
    while read -r commit conclusion url; do
        [ -n "$commit" ] || continue
        if [ "$commit" = "$head" ]; then
            result=$conclusion; where="on this commit: $url"; break
        elif [ "$workflow" != ci ] && git merge-base --is-ancestor "$commit" "$head" 2>/dev/null; then
            result=$conclusion; where="on $commit, its newest run before this commit: $url"; break
        fi
    done <<RUNS
$runs
RUNS
    echo "$workflow.yml: $result, $where"
    if [ "$result" != success ]; then
        red=1
        if [ "$anyway" = true ]; then level=warning; else level=error; fi
        echo "::$level::$workflow.yml is not green ($(echo "$result" | tr _ ' ')), $where"
    fi
done

if [ "$red" -eq 0 ]; then
    echo "CI is green on $head"
elif [ "$anyway" = true ]; then
    echo "::warning::CI is not green on $head: released anyway, as chosen in the form"
else
    echo "::error::CI is not green on $head: no release. Run the red workflow again (or wait for it), then re-run this job. To release without it, start the release from the form with \"release_anyway\" (delete a tag pushed by hand first)"
    exit 1
fi
