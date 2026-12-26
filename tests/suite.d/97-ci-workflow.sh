# CI workflow helpers (sourced by tests/run_mock_suite.sh; bash, set -e)

# .github/scripts/code_changed.sh, docs_tests.sh, tests/run_docs_tests.sh: the builds and firmware
# tests are skipped only for a change made of documents, whose own tests run alone
sh "$SCRIPT_DIR/test_ci_code_changed.sh"

# .github/scripts/last_green.sh, changed_files.sh, kernel_changed.sh: a push lists everything
# since the last commit of main whose CI run passed (a docs-only push never turns failed tests on
# main green, and a merge whose run was replaced is still checked); the kernels build when the
# list names a kernel source or is empty
sh "$SCRIPT_DIR/test_ci_changed_files.sh"

# app-ui.yml, installer.yml, host-tools.yml: they run for every file their tests read
python3 "$SCRIPT_DIR/test_ci_workflow_paths.py"

# tests/suite_groups.sh: every firmware test file runs in exactly one CI group, and the CI matrix
# runs every group. CI also runs this check in its own step on every machine (a matrix that left
# out the group with this file would leave the check out too); this run is for local full suites.
sh "$SCRIPT_DIR/test_suite_groups.sh"

# .github/scripts/release_ci.sh, the first job of release.yml: no release when CI is not green on its
# commit, unless the form says so
python3 "$SCRIPT_DIR/test_release_ci.py"

# .github/workflows/app-release.yml, scripts/app_release.py: the releases of the web app and of
# hng-core start no firmware release and are never the "latest" one the Hub's updater reads
python3 "$SCRIPT_DIR/test_app_release.py"

# scripts/app_size.py: the new app's size recorded at each release, after those before it
python3 "$SCRIPT_DIR/test_app_size.py"

# docs/TEST_COVERAGE.md names tests that exist, every API.md section has a row, every test file runs
python3 "$SCRIPT_DIR/test_coverage_map.py"

# scripts/draft_release_notes.py: the draft of the release notes from saved pull requests
python3 "$SCRIPT_DIR/test_draft_release_notes.py"
