#!/usr/bin/env python3
"""The workflows that run only for some paths run for every file their tests read.

A test that compares its own side with another file (the app with rf_proto.h, a tool with
remote_slots.h) says nothing when that file changes and its workflow does not start: the next pull
request of somebody else then turns red. Checked for app-ui.yml, installer.yml, installer-app.yml
and host-tools.yml, against the files their tests name. A name put together at run time is not found.

Also: a pull request and a push have the same list, and the check workflows (a release waits for them)
run for pull requests to every branch, only read, and have a time limit for every job. No PyYAML: app-ui.yml and installer.yml run this test too, as a
change of the app alone does not run the firmware suite.
"""
import pathlib
import posixpath
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
WORKFLOWS = ROOT / ".github" / "workflows"
TRACKED = subprocess.run(["git", "-c", "core.quotePath=false", "ls-files"], cwd=ROOT, capture_output=True,
                         text=True, check=True).stdout.splitlines()
failed = []


def check(ok, what):
    print(("  PASS " if ok else "  FAIL ") + what)
    if not ok:
        failed.append(what)


def read(path):
    return (ROOT / path).read_text(encoding="utf-8", errors="replace")


def patterns(workflow):
    """The paths list of a workflow, written once: the pull requests take it with *paths."""
    text = (WORKFLOWS / workflow).read_text(encoding="utf-8")
    m = re.search(r"^    paths: &paths\n((?:      .*\n)+)", text, re.M)
    if not m or text.count("paths:") != 2 or "    paths: *paths\n" not in text:
        return []
    return re.findall(r"^      - '([^']+)'$", m[1], re.M)


def regex(pattern):
    parts = re.split(r"(\*\*|\*)", pattern)
    return re.compile("".join({"**": ".*", "*": "[^/]*"}.get(p, re.escape(p)) for p in parts))


def runs_for(path, wanted):
    """As GitHub decides it: the last pattern that matches counts, "!" takes a path out."""
    hit = False
    for pattern in wanted:
        if regex(pattern.lstrip("!")).fullmatch(path):
            hit = not pattern.startswith("!")
    return hit


def named_by_app(folder):
    """{file outside app/: the test that names it}. A test reads "../../payload/source/x.h", or the
    folder and the name apart ("../../payload/source", "x.h"), or a pattern ("../../tests/x/ws_*.ndjson")."""
    found = {}
    for path in TRACKED:
        if not path.startswith(folder) or not re.search(r"\.(test\.ts|svelte|e2e\.ts|spec\.ts)$", path):
            continue
        quoted = set(re.findall(r"""["'`]([^"'`\n$]+)""", read(path)))
        starts = {posixpath.normpath(re.sub(r"^(?:\.\./)+|\?\w+$", "", q)) for q in quoted if q.startswith("../")}
        names = {posixpath.normpath(s + "/" + q) for s in starts for q in quoted if not q.startswith((".", "/"))}
        for file in TRACKED:
            if file.startswith("app/"):
                continue
            if file in starts or file in names or any("*" in s and regex(s).fullmatch(file) for s in starts):
                found[file] = path
    return found


def named_by_host_tools():
    run = read("tests/run_host_tools.sh") + "".join(
        read(p) for p in TRACKED if re.fullmatch(r"tests/suite\.d/[^/]*host-tools[^/]*\.sh", p))
    found = {}
    for name in sorted(set(re.findall(r"\btest_\w+\.(?:py|sh)\b", run))):
        test = "tests/" + name
        found[test] = "itself"
        # ROOT / "payload" / "x.h" and join(ROOT, "payload", "x.h") as payload/x.h
        text = re.sub(r"""["']\s*[/,]\s*["']""", "/", read(test))
        for file in TRACKED:
            # documents: the job "docs-tests" of ci.yml runs the tests that read them
            if file.startswith("docs/") or file.endswith(".md"):
                continue
            if file in text if "/" in file else re.search(r"""["'/]%s["']""" % re.escape(file), text):
                found[file] = test
    return found


def main():
    print("[-] CI: the paths each workflow runs for")
    assert runs_for("a/b/c.py", ["**.py"]) and not runs_for("a/b", ["a/*/c", "a"])
    assert not runs_for("a/x.txt", ["a/**", "!a/*.txt"]) and not runs_for("a/b/c", ["a/*"])

    app = named_by_app("app/ui/")
    installer = named_by_app("app/installer/")
    tools = named_by_host_tools()
    # what the search must find, each written in another way: else it checks nothing
    for found, file in ((app, "payload/source/cmd_class.h"), (app, "payload/source/rf_proto.h"),
                        (app, "tests/fixtures/ha/snapshot.json"),
                        (app, "tests/fixtures/ha/ws_activity_switch.ndjson"), (app, "payload/source/hub_btstack/bt_hid.c"),
                        (installer, "docs/images/logo.png"), (installer, "tools/diagnose.py"),
                        (tools, "payload/source/remote_slots.h"), (tools, "VERSION"),
                        (tools, "payload/config/cacert.pem"), (tools, "tests/test_prebuilt_hashes.sh")):
        check(file in found, "found as read by a test: " + file)
    for workflow, found in (("app-ui.yml", app), ("installer.yml", installer), ("host-tools.yml", tools)):
        wanted = patterns(workflow)
        check(bool(wanted), workflow + ": one list of paths, for pushes and pull requests")
        missing = ["%s (%s)" % (f, t) for f, t in sorted(found.items()) if not runs_for(f, wanted)]
        check(not missing, "%s runs for the %d files its tests read%s" % (
            workflow, len(found), "" if not missing else ", but not for: " + ", ".join(missing)))
    logos = [f for f in installer if f.startswith("docs/")]
    check(all(runs_for(f, patterns("installer-app.yml")) for f in logos), "installer-app.yml runs for the logos")

    # the sanitizers: for the parts of the suite, not for the texts and times next to them
    wanted = patterns("c-checks.yml")
    for file, want in (("tests/suite.d/97-ci-workflow.sh", True), ("payload/source/rf_proto.h", True),
                       ("tests/suite.d/README.md", False), ("tests/suite.d/times.txt", False)):
        check(file in TRACKED and runs_for(file, wanted) == want,
              "c-checks.yml %s for %s" % ("runs" if want else "does not run", file))

    for workflow in ("ci.yml", "host-tools.yml", "app-ui.yml", "app-rust.yml", "app-mcp.yml", "c-checks.yml",
                     "installer.yml", "installer-app.yml"):
        head, jobs = (WORKFLOWS / workflow).read_text(encoding="utf-8").split("\njobs:\n")
        check(re.search(r"^  pull_request:\n(?:    .*\n)*?    branches: \[ '\*\*' \]$", head, re.M),
              workflow + ": pull requests to every branch")
        check("\npermissions:\n  contents: read\n\n" in head + "\n\n", workflow + ": only reads")
        jobs = re.split(r"(?m)^(?=  [\w-]+:$)", jobs)[1:]
        assert jobs, workflow
        without = [job.split(":")[0].strip() for job in jobs if "\n    timeout-minutes: " not in job]
        check(not without, "%s: every job has a time limit %s" % (workflow, " ".join(without)))

    # an update of the CA bundle must not end green and unseen, nor ask for what the token may not do
    bundle = (WORKFLOWS / "update-ca-bundle.yml").read_text(encoding="utf-8")
    check("pull-requests:" not in bundle and "|| true" not in bundle and bundle.endswith("\n          exit 1\n"),
          "update-ca-bundle.yml: an update ends the run red, with its link")

    if failed:
        print("[!] test_ci_workflow_paths: %d failed" % len(failed))
        return 1
    print("[+] test_ci_workflow_paths: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
