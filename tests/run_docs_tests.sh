#!/bin/bash
# The tests of the documents alone, for a change that touches only documents: seconds instead of
# the whole firmware suite. Reads the test files on stdin, as .github/scripts/docs_tests.sh prints
# them, and runs them all, also after one failed. By hand, from the repository root (only when
# .github/scripts/code_changed.sh says "false" for the same list, else the suite is needed too):
#
#   git diff --no-renames --name-only upstream/main | sh .github/scripts/docs_tests.sh | bash tests/run_docs_tests.sh
#
# Needs PyYAML, and the host gcc for the tests that start hub_daemon.
set -u
cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 1
failed=""
count=0
while IFS= read -r test; do
    [ -n "$test" ] || continue
    if [ "$test" = "all" ]; then
        echo "[!] A test that does not run alone reads a changed document: run tests/run_mock_suite.sh too"
        failed="$failed all"
        continue
    fi
    count=$((count + 1))
    echo "[-] $test"
    # stdin is the list: no test may read from it
    case "$test" in
        # with hub_daemon, as the suite runs it: without, its live checks are skipped
        tests/test_openapi.py) python3 "$test" --harness --port 9262 </dev/null ;;
        tests/*.py) python3 "$test" </dev/null ;;
        tests/*.sh) bash "$test" </dev/null ;;
        tests/*.mjs) node "$test" </dev/null ;;
        *) echo "no test: $test"; false ;;
    esac || failed="$failed $test"
done
[ -z "$failed" ] || { echo "[!] Document tests failed:$failed"; exit 1; }
echo "[+] $count document test(s) passed"
