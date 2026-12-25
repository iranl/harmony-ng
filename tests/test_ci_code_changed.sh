#!/bin/sh
# .github/scripts/code_changed.sh: CI skips the builds and firmware tests only for a change made
# of Markdown files that no test names and files of the new app that have their own workflow.
# Runs in a scratch tree with its own tests/ folder.
# (File names are built from two parts so that this file does not name them itself.)
set -u
SCRIPT="$(cd "$(dirname "$0")/.." && pwd)/.github/scripts/code_changed.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/tests"
read_doc="docs/READ_BY""_A_TEST.md"
prose="docs/PROSE""_ONLY.md"
echo "open(\"$read_doc\")" > "$work/tests/test_reads_a_doc.py"
cited="docs/CITED""_ONLY.md"
by_name="BY""_NAME.md"
printf '%s\n' "# The format is in docs/CITED""_ONLY.md, section 3." "x = 1  # see CITED""_ONLY.md 2.1" \
    > "$work/tests/test_cites_a_doc.py"
printf '%s\n' "doc = ROOT / \"docs\" / \"BY""_NAME.md\"" > "$work/tests/test_reads_by_name.py"
read_app="app/ui/src/READ_BY""_A_TEST.ts"
echo "open(\"$read_app\")" > "$work/tests/test_reads_an_app_file.py"

fail=0
check() {
    want=$1; label=$2; shift 2
    got=$(cd "$work" && printf '%s\n' "$@" | sh "$SCRIPT" 2>/dev/null)
    if [ "$got" = "$want" ]; then echo "  ok   $label"; else echo "  FAIL $label: got '$got', want '$want'"; fail=1; fi
}
echo "CI code_changed.sh"
check false "one prose file" "$prose"
check false "prose files only, also at the root" "$prose" "OTHER""_PROSE.md"
check true  "a Markdown file a test reads" "$read_doc"
check false "a Markdown file tests only cite in comments" "$cited"
check true  "a Markdown file a test reads by its name in quotes" "docs/$by_name"
check true  "a Markdown file under tools/" "tools/bin/READ""ME.md"
check true  "a Markdown file under build/" "build/vendor/READ""ME.md"
check false "a Markdown file under app/ docs is still prose" "docs/app/NOTES""_X.md"
check true  "prose plus a source file" "$prose" "payload/source/hub_daemon.c"
check true  "prose plus a workflow" "$prose" ".github/workflows/ci.yml"
check true  "a source file" "payload/source/rf_main.c"
check true  "nothing listed" ""
check true  "a Markdown file under tests/" "tests/fixtures/x""y.md" 
check false "app/ui files only" "app/ui/src/App""_x.svelte" "app/ui/package""_x.json"
check false "Rust workspace files only" "app/Cargo"".toml" "app/Cargo"".lock" "app/core/src/lib""_x.rs" "app/cli/src/main""_x.rs" "app/hub-account/src/lib""_x.rs" "app/plugins/src/lib""_x.rs" "app/remotes/src/lib""_x.rs"
check false "app/installer files only" "app/installer/src/App""_x.svelte" "app/installer/src-tauri/src/lib""_x.rs"
check true  "app/installer plus the script it runs" "app/installer/src/App""_x.svelte" "tools/install""_hub.py"
check false "app files plus prose" "app/ui/src/main""_x.ts" "$prose"
check true  "an app file a test names" "$read_app"
check true  "app/ui plus a source file" "app/ui/src/main""_x.ts" "payload/source/hub_daemon.c"
check true  "another folder under app/" "app/desktop/src/main""_x.rs"
check true  "a path that only starts like app/ui" "app/uikit/x""_x.ts"
check true  "an app workflow" ".github/workflows/app-ui.yml"
[ "$fail" -eq 0 ] && echo "test_ci_code_changed: all checks passed"
exit "$fail"
