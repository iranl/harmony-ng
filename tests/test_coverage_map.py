#!/usr/bin/env python3
"""
docs/TEST_COVERAGE.md stays true to the repository, and no test file is forgotten:
- every test the map names exists; a row marked "asserted" or "partly" names one, a "none" row
  does not, and "partly" and "none" rows say what is missing
- every numbered section of docs/API.md has a row (a new section: add one, "none" is allowed)
- every tests/test_* file is named by a suite part, a runner or a workflow: 12 test files once
  passed, and nothing ran them
"""

import glob
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
MAP = os.path.join(ROOT, "docs", "TEST_COVERAGE.md")
TEST_NAME = r"test_\w+\.(?:py|c|sh|mjs|js)"
failures = []


def check(bad, name):
    print("  %s %s%s" % ("FAIL" if bad else "PASS", name, ": " + "; ".join(bad) if bad else ""))
    if bad:
        failures.append(name)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def main():
    print("[-] docs/TEST_COVERAGE.md and the test files")
    text = read(MAP)
    tests = {os.path.basename(p) for p in glob.glob(os.path.join(ROOT, "tests", "test_*")) if os.path.isfile(p)}
    named = set(re.findall(r"\b" + TEST_NAME, text))
    check(sorted(named - tests), "every test the map names exists")

    # | Feature | Tests | Proof | Missing |
    rows = [[cell.strip() for cell in line[1:-1].split("|")]
            for line in re.findall(r"^\|.*\|$", text, re.M) if re.search(r"\| *(?:asserted|partly|none) *\|", line)]
    wrong = [row[0] for row in rows if len(row) != 4
             or (re.search(TEST_NAME, row[1]) is None) != (row[2] == "none")
             or (row[2] != "asserted" and not row[3])]
    check(wrong if rows else ["no rows"], "every row has its tests and what is missing (%d rows)" % len(rows))

    sections = re.findall(r"^### (\d+\.\d+[a-z]?) ", read(os.path.join(ROOT, "docs", "API.md")), re.M)
    api = text.split("## 1. ", 1)[-1].split("\n## 2. ", 1)[0]
    check([s for s in sections if not re.search(r"^\| (?:[\d.a-z, ]+, )?%s[ ,]" % re.escape(s), api, re.M)],
          "every section of API.md has a row")

    runners = glob.glob(os.path.join(ROOT, "tests", "suite.d", "*.sh")) + glob.glob(os.path.join(ROOT, ".github", "workflows", "*.yml"))
    runners += [os.path.join(ROOT, "tests", n) for n in ("run_mock_suite.sh", "run_host_tools.sh", "run_tests.sh")]
    run = "\n".join(read(p) for p in runners)
    check(sorted(t for t in tests if not re.search(r"\b%s\b" % re.escape(os.path.splitext(t)[0]), run)),
          "every test file is run by a suite part, a runner or a workflow")

    if failures:
        print("[!] test_coverage_map: %d failure(s)" % len(failures))
        return 1
    print("[+] test_coverage_map: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
