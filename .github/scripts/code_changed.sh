#!/bin/sh
# Does a change need the builds and the firmware tests? Reads the changed paths, one per line,
# on stdin (run from the repository root) and prints "true" or "false".
# "false" only when every changed file is either
# - a Markdown file that no test reads: such files are prose only (the roadmap, guides). A test
#   reads a file by naming it in quotes ("API.md", '.../API.md'); a name in a comment or a
#   docstring is a reference, not a read. Markdown files under build/, scripts/ and tools/ are
#   not prose: tests scan the text of those folders. Or
# - a file of the new app that has its own workflow: app/ui (app-ui.yml), the Rust workspace
#   app/Cargo.toml, app/Cargo.lock, app/core, app/cli, app/hub-account, app/plugins, app/remotes
#   (app-rust.yml) and app/installer (installer.yml, installer-app.yml), unless a test under
#   tests/ names its path. Those workflows test the app; the firmware does not use it.
# A Markdown file a test reads (DEV_BUILDS.md, the SmartIR lists, ...) still runs everything, and so does
# any file under tests/ or .github/, any other file under app/, and an empty list (nothing to
# compare: run, to be safe).
run=false
count=0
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
            else
                echo "app, own workflow: $path" >&2
            fi
            ;;
        build/*.md|scripts/*.md|tools/*.md)
            echo "tests needed: $path (tests scan this folder)" >&2
            run=true
            ;;
        *.md)
            name=${path##*/}
            quoted=$(printf '%s' "$name" | sed 's/[.[\*^$]/\\&/g')
            if grep -rqE -- "[\"'/]$quoted[\"']" tests; then
                echo "tests needed: $path (read by a test)" >&2
                run=true
            else
                echo "prose only: $path" >&2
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
