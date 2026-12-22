# CI workflow helpers (sourced by tests/run_mock_suite.sh; bash, set -e)

# .github/scripts/code_changed.sh: the builds and firmware tests are skipped only for a change
# made of Markdown files that no test names
sh "$SCRIPT_DIR/test_ci_code_changed.sh"

# .github/scripts/changed_files.sh, previous_run.sh, kernel_changed.sh: a push lists all its
# commits; the list for the docs-only skip only after a green run on the commit before it (a
# docs-only push never turns failed tests on main green); the kernels build when the list names
# a kernel source or is empty
sh "$SCRIPT_DIR/test_ci_changed_files.sh"

# tests/suite_groups.sh: every firmware test file runs in exactly one CI group, and the CI matrix
# runs every group. CI also runs this check in its own step on every machine (a matrix that left
# out the group with this file would leave the check out too); this run is for local full suites.
sh "$SCRIPT_DIR/test_suite_groups.sh"

# .github/workflows/app-release.yml, scripts/app_release.py: the releases of the web app and of
# hng-core start no firmware release and are never the "latest" one the Hub's updater reads
python3 "$SCRIPT_DIR/test_app_release.py"

# scripts/app_size.py: the new app's size recorded at each release, after those before it
python3 "$SCRIPT_DIR/test_app_size.py"

# docs/TEST_COVERAGE.md names tests that exist, every API.md section has a row, every test file runs
python3 "$SCRIPT_DIR/test_coverage_map.py"

# scripts/draft_release_notes.py: the draft of the release notes from saved pull requests
python3 "$SCRIPT_DIR/test_draft_release_notes.py"
