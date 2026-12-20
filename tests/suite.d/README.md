# Test groups

All firmware tests live in this folder: `tests/run_mock_suite.sh` builds the mock hardware
library and then sources every `*.sh` file here, in name order. A file here runs in the suite's
shell, so it can use `build_test`, `SCRIPT_DIR`, `REPO_ROOT` and `BUILD_DIR`, and a failing
command stops the suite as usual (`set -e`).

Every file name starts with two digits; the suite stops on one that does not. The digits set the
order the full suite runs the files in.

CI runs the files in six groups on separate machines at the same time (`SUITE_GROUP=<g>` with
`SUITE_GROUPS=6`). `tests/suite_groups.sh` deals the files into the groups by the seconds each
takes on a CI machine, listed in `times.txt` here: longest first, each to the group with the least
so far, so the groups end about the same length. A file not in `times.txt` counts as 60 s, so a
new file needs no line there; add one (or update one) when a file takes much longer than that.
Within a group the files run in name order. A file must not need anything another file builds or
writes: which files share a machine changes whenever a time does.

To refresh `times.txt` (when one group gets much longer than the others): take a green CI run on
main that ran the firmware tests (a docs-only push skips them), `gh run view <run id> --log >
ci.log`, and read the timestamps of the `[-] Test group <name>` lines of each "Firmware Tests"
job. A file's seconds run from its line to the next one in the same job (the last file: to the
job's `GROUP <g> OF 6` line). Round to whole seconds, and write the commit and the run id in the
comment at the top. A file's time also depends on the files that ran before it on the same
machine (`tests/hub_harness.py` builds the Hub test binary once and later files reuse it), so
about a minute between the groups is normal.

Files named `*host-tools*.sh` test the tools that run on the user's computer: `tests/run_host_tools.sh`
sources them instead, and `tests/run_mock_suite.sh` skips them. There they can use `SCRIPT_DIR`,
`REPO_ROOT` and `BUILD_DIR` (not `build_test`).