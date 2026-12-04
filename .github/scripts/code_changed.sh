#!/bin/sh
# Does a change need the builds and the firmware tests? Reads the changed paths, one per line,
# on stdin (run from the repository root) and prints "true" or "false".
# "false" only when every changed file is either
# - a Markdown file that no test names: such files are prose only (the roadmap, guides), or
# - a file of the new app that has its own workflow: app/ui (app-ui.yml) and the Rust
#   workspace app/Cargo.toml, app/Cargo.lock, app/core, app/cli (app-rust.yml), unless a test
#   under tests/ names its path. Those workflows test the app; the firmware does not use it.
# A Markdown file a test reads (API.md, the RF protocol, ...) still runs everything, and so does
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
        app/ui/*|app/core/*|app/cli/*|app/Cargo.toml|app/Cargo.lock)
            if grep -rqF -- "$path" tests; then
                echo "tests needed: $path (named in tests/)" >&2
                run=true
            else
                echo "app, own workflow: $path" >&2
            fi
            ;;
        *.md)
            name=${path##*/}
            if grep -rqF -- "$name" tests; then
                echo "tests needed: $path (named in tests/)" >&2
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
