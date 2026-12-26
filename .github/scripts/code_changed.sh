#!/bin/sh
# Does a change need the builds and the firmware tests? Reads the changed paths, one per line,
# on stdin (run from the repository root) and prints "true" or "false".
# "false" only when every changed file is either
# - a document: a Markdown file, docs/openapi.yaml, docs/index.html or a picture in docs/images.
#   The tests that read it run on their own, in the job "docs-tests" of ci.yml
#   (.github/scripts/docs_tests.sh finds them). Only when one of them cannot run alone, the
#   firmware suite runs too. Markdown files under build/, scripts/ and tools/ are
#   no documents: tests scan the text of those folders. Or
# - a file of the new app that has its own workflow: app/ui (app-ui.yml), the Rust workspace
#   app/Cargo.toml, app/Cargo.lock, app/core, app/cli, app/hub-account, app/plugins, app/remotes
#   (app-rust.yml) and app/installer (installer.yml, installer-app.yml), unless a test under
#   tests/ names its path. Those workflows test the app; the firmware does not use it.
# Any file under tests/ or .github/ still runs everything, and so do any other file under app/ and
# an empty list (nothing to compare: run, to be safe).
here=$(dirname "$0")
run=false
count=0
# True when a test that does not run alone reads this document, and when there is no answer (the
# script is missing or failed)
needs_suite() {
    tests=$(printf '%s\n' "$1" | sh "$here/docs_tests.sh" 2>/dev/null) || return 0
    printf '%s\n' "$tests" | grep -qx all
}
while IFS= read -r path; do
    [ -n "$path" ] || continue
    count=$((count + 1))
    case "$path" in
        tests/*|.github/*)
            echo "tests needed: $path" >&2
            run=true
            ;;
        app/ui/*|app/core/*|app/cli/*|app/hub-account/*|app/plugins/*|app/remotes/*|app/installer/*|app/Cargo.toml|app/Cargo.lock)
            if grep -rqF -- "$path" tests; then
                echo "tests needed: $path (named in tests/)" >&2
                run=true
            elif [ "${path%.md}" != "$path" ] && needs_suite "$path"; then
                echo "tests needed: $path (read by a test that does not run alone)" >&2
                run=true
            else
                echo "app, own workflow: $path" >&2
            fi
            ;;
        build/*.md|scripts/*.md|tools/*.md)
            echo "tests needed: $path (tests scan this folder)" >&2
            run=true
            ;;
        docs/openapi.yaml|docs/index.html|docs/images/*|*.md)
            if needs_suite "$path"; then
                echo "tests needed: $path (read by a test that does not run alone)" >&2
                run=true
            else
                echo "document: $path" >&2
            fi
            ;;
        *)
            echo "tests needed: $path" >&2
            run=true
            ;;
    esac
done
[ "$count" -gt 0 ] || { echo "no changed files listed: running everything" >&2; run=true; }
echo "$run"
