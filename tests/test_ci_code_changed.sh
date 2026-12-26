#!/bin/sh
# .github/scripts/code_changed.sh: CI skips the builds and firmware tests only for a change made
# of documents, whose tests run alone, and files of the new app that have their own workflow.
# .github/scripts/docs_tests.sh: names the tests that read the changed documents, or "all" when one
# cannot run alone. tests/run_docs_tests.sh: runs them all and fails when one fails.
# Runs in a scratch tree with its own tests/ folder.
# (File names are built from two parts so that this file does not name them itself.)
set -u
REPO="$(cd "$(dirname "$0")/.." && pwd)"
SCRIPT="$REPO/.github/scripts/code_changed.sh"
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
# read by things that do not run alone: a C test, a suite part, a file with an unusual name
in_c="docs/READ_BY""_C.md"
echo "f = fopen(\"$in_c\", \"r\");" > "$work/tests/test_reads_in_c.c"
echo "f = fopen(\"../docs/images/READ""_BY_C.png\", \"r\"); g(\"/icons/a""_b.png\");" > "$work/tests/test_reads_a_picture.c"
in_part="docs/READ_BY""_A_PART.md"
mkdir "$work/tests/suite.d"
echo "grep x \"$in_part\"" > "$work/tests/suite.d/10-part.sh"
odd="docs/READ_BY""_ODD.md"
echo "open(\"$odd\")" > "$work/tests/test_a;b.py"
api="docs/open""api.yaml"
echo "open(\"$api\")" > "$work/tests/test_reads_the_spec.sh"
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
check false "a Markdown file a test reads: the test runs alone" "$read_doc"
check false "the API specification: its tests run alone" "$api"
check true  "another YAML file under docs/" "docs/other""_x.yaml"
check false "a picture and the page of docs/" "docs/images/a""_b.png" "docs/images/themes/a""_b.jpg" "docs/index"".html"
check true  "a picture elsewhere" "android-app/public/a""_b.png"
check true  "a picture a C test reads by its path" "docs/images/READ""_BY_C.png"
check true  "a Markdown file a C test reads" "$in_c"
check true  "an app's Markdown file a C test reads" "app/ui/READ_BY""_C.md"
check true  "a Markdown file a suite part reads" "$in_part"
check true  "a Markdown file read by a test with an unusual name" "$odd"
check true  "a read Markdown file plus a source file" "$read_doc" "payload/source/hub_daemon.c"
check false "a Markdown file tests only cite in comments" "$cited"
check false "a Markdown file a test reads by its name in quotes" "docs/$by_name"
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
# without docs_tests.sh next to it a document runs everything
mkdir "$work/alone"
cp "$SCRIPT" "$work/alone/"
got=$(cd "$work" && echo "$prose" | sh alone/code_changed.sh 2>/dev/null)
if [ "$got" = true ]; then echo "  ok   no docs_tests.sh: everything runs"; else echo "  FAIL no docs_tests.sh: got '$got'"; fail=1; fi

echo "CI docs_tests.sh"
links="tests/test_release_bundle""_docs.py"
docs() {
    want=$1; label=$2; shift 2
    got=$(cd "$work" && printf '%s\n' "$@" | sh "$REPO/.github/scripts/docs_tests.sh" 2>/dev/null | tr '\n' ' ')
    if [ "$got" = "$want" ]; then echo "  ok   $label"; else echo "  FAIL $label: got '$got', want '$want'"; fail=1; fi
}
docs "tests/test_reads_a_doc.py $links " "a read document: its test and the links" "$read_doc"
docs "tests/test_reads_a_doc.py tests/test_reads_by_name.py $links " "two documents: each test once" "$read_doc" "docs/$by_name" "$prose"
docs "$links " "a document no test reads: the links" "$prose"
docs "$links " "a document tests only cite in comments: the links" "$cited"
docs "tests/test_reads_the_spec.sh $links " "the API specification" "$api"
docs "tests/test_reads_a_doc.py $links " "a document next to a source file" "payload/source/hub_daemon.c" "$read_doc"
docs "" "a source file alone" "payload/source/hub_daemon.c"
docs "$links " "a Markdown file outside docs/ no test reads: a link can lead to it" "OTHER""_PROSE.md"
docs "$links " "a Markdown file under tests/, the same" "tests/suite.d/READ""ME.md"
docs "$links " "a picture of docs/ whose name a test uses for another file" "docs/images/a""_b.png"
docs "all $links " "a picture of docs/ a C test reads by its path" "docs/images/READ""_BY_C.png"
docs "$links " "nothing listed" ""
docs "$links " "the README" "READ""ME.md"
docs "all tests/test_reads_a_doc.py $links " "read by a C test: the suite, and the tests that run alone" "$read_doc" "$in_c"
docs "all tests/test_reads_a_doc.py $links " "read by a suite part" "$in_part" "$read_doc"
docs "all $links " "read by a test with an unusual name" "$odd"
# every document of this repository: its tests run alone (else a change of it runs everything)
got=$(cd "$REPO" && git ls-files '*.md' docs | sh .github/scripts/docs_tests.sh 2>&1 | grep "not run alone")
if [ -z "$got" ]; then echo "  ok   no document here needs the whole suite"; else echo "  FAIL $got"; fail=1; fi

echo "tests/run_docs_tests.sh"
mkdir -p "$work/run/tests"
cp "$REPO/tests/run_docs_tests.sh" "$work/run/tests/"
echo "print('py ran')" > "$work/run/tests/test_a.py"
echo "cat; echo sh ran" > "$work/run/tests/test_b.sh"
echo "raise SystemExit(1)" > "$work/run/tests/test_bad.py"
run() {
    want=$1; label=$2; shift 2
    out=$(printf '%s\n' "$@" | bash "$work/run/tests/run_docs_tests.sh" 2>&1); rc=$?
    ran=$(printf '%s\n' "$out" | grep -c ' ran$')
    if [ "$rc $ran" = "$want" ]; then echo "  ok   $label"; else echo "  FAIL $label: got '$rc $ran', want '$want'"; fail=1; fi
}
run "0 2" "runs every test of the list, and none reads the list" tests/test_b.sh tests/test_a.py
run "1 2" "goes on after a failed test, and fails" tests/test_bad.py tests/test_a.py tests/test_b.sh
run "1 1" "all: says to run the suite too" all tests/test_a.py
run "1 1" "a file that is no test fails" payload/x tests/test_a.py

# Tests with arguments get the same ones as in the suite: test_openapi.py without its own skips the
# checks against hub_daemon and still passes
args=$(cd "$REPO" && git ls-files '*.md' docs/open""api.yaml | sh .github/scripts/docs_tests.sh 2>/dev/null | while IFS= read -r t; do
    n=$(basename "$t")
    grep -hE "(python3|bash|sh|node) .*/$n\"? +-" tests/suite.d/*.sh tests/run_host_tools.sh | sed "s|.*/$n\"* *|$t |"
done | sort -u)
want=0
while IFS=' ' read -r t rest; do
    [ -n "$t" ] || continue
    want=$((want + 1))
    if grep -qF "$t) python3 \"\$test\" $rest </dev/null" "$REPO/tests/run_docs_tests.sh"; then
        echo "  ok   $(basename "$t") gets the suite's arguments: $rest"
    else
        echo "  FAIL $(basename "$t"): the suite runs it with: $rest"; fail=1
    fi
done <<EOF
$args
EOF
[ "$want" -gt 0 ] || { echo "  FAIL no document test with arguments found in the suite"; fail=1; }

# ci.yml: the job takes the list from the same changed files, never pastes it into a script
ci="$REPO/.github/workflows/ci.yml"
if grep -qF 'docs_tests.sh < "$RUNNER_TEMP/changed.txt"' "$ci" &&
   grep -qF 'DOCS_TESTS: ${{ needs.changes.outputs.docs_tests }}' "$ci" &&
   grep -qF 'bash tests/run_docs_tests.sh' "$ci"; then
    echo "  ok   ci.yml runs the tests of the documents"
else
    echo "  FAIL ci.yml does not run the tests of the documents"; fail=1
fi
[ "$fail" -eq 0 ] && echo "test_ci_code_changed: all checks passed"
exit "$fail"
