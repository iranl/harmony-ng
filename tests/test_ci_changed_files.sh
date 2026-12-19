#!/bin/sh
# .github/scripts/changed_files.sh: the files a CI run checks. A push lists every commit it
# brought, only when CI passed on the commit before it; no list (everything runs) whenever the
# commit before is unknown, cannot be fetched or was not green. Runs against a scratch "origin"
# and a depth-2 clone of it, as GitHub checks out a push.
set -u
SCRIPT="$(cd "$(dirname "$0")/.." && pwd)/.github/scripts/changed_files.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_SYSTEM=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@t GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@t
fail=0
echo "CI changed_files.sh"

src="$work/src"
git init -q -b main "$src"
mkdir -p "$src/docs" "$src/payload" "$src/build/kernel6"
echo a > "$src/docs/GUIDE.md"
printf 'line %s, enough text for git to see a rename\n' 1 2 3 4 5 6 7 8 > "$src/payload/big.c"
echo k > "$src/build/kernel6/k.c"
git -C "$src" add -A && git -C "$src" commit -qm base
git init -q --bare -b main "$work/origin.git"
git -C "$work/origin.git" config uploadpack.allowAnySHA1InWant true
commit() { git -C "$src" add -A && git -C "$src" commit -qm "$1" && git -C "$src" rev-parse HEAD; }
A=$(git -C "$src" rev-parse HEAD)
echo 'int b;' >> "$src/payload/big.c"; commit code >/dev/null
echo b >> "$src/docs/GUIDE.md"; commit docs >/dev/null
echo c >> "$src/docs/GUIDE.md"; B=$(commit docs2)
git -C "$src" mv payload/big.c docs/BIG.md; C=$(commit rename)

# push <head>: origin main moves to <head>, then a fresh depth-2 clone, as a push checkout
push() {
    git -C "$src" push -qf "$work/origin.git" "$1:refs/heads/main" 2>/dev/null
    rm -rf "$work/co"
    git clone -q --depth=2 "file://$work/origin.git" "$work/co" 2>/dev/null
}
# check <want> <label> <args...>: runs the script in the clone; <want> is the list, one space between paths
check() {
    want=$1; label=$2; shift 2
    got=$(cd "$work/co" && sh "$SCRIPT" "$@" 2>/dev/null); rc=$?
    got=$(printf '%s' "$got" | tr '\n' ' ')  # the last newline is already gone
    if [ "$rc" -eq 0 ] && [ "$got" = "$want" ]; then echo "  ok   $label"; else echo "  FAIL $label: got '$got' (rc $rc), want '$want'"; fail=1; fi
}

push "$B"
check "docs/GUIDE.md payload/big.c" "a push of three commits lists them all (before is past the clone's depth)" push "$A" success
check "" "the run before failed: no list" push "$A" failure
check "" "the run before was cancelled: no list" push "$A" cancelled
check "" "the run before is still going: no list" push "$A" in_progress
check "" "no run before: no list" push "$A" ""
check "" "no commit before: no list" push "" success
check "" "commit before all zeros: no list" push 0000000000000000000000000000000000000000 success
check "" "a commit before that origin does not have: no list" push 1234567890123456789012345678901234567890 success
push "$C"
check "docs/BIG.md payload/big.c" "a rename lists the old path and the new" push "$B" success
check "" "a push that changes nothing lists nothing" push "$C" success

# a pull request: the checkout is the merge into main, main its first parent
# (main moves on after the branch: its own change is not part of the list)
git -C "$src" checkout -q -b feature "$C"
echo 'int c;' > "$src/payload/new.c"; commit feature >/dev/null
git -C "$src" checkout -q main
echo d >> "$src/docs/GUIDE.md"; commit main-moves-on >/dev/null
git -C "$src" merge -q --no-ff feature -m merge
push "$(git -C "$src" rev-parse HEAD)"
check "payload/new.c" "a pull request lists its change against main" pull_request "" ""

[ "$fail" -eq 0 ] && echo "test_ci_changed_files: all checks passed"
exit "$fail"
