#!/bin/sh
# .github/scripts/changed_files.sh: the files a CI run checks. A push lists everything since the
# last commit of main whose CI run passed. No list (everything runs) whenever that commit is
# unknown or cannot be fetched. Runs against a scratch "origin" and a depth-2 clone of it, as
# GitHub checks out a push.
# Also .github/scripts/last_green.sh (which commit that is, with a stand-in gh),
# .github/scripts/kernel_changed.sh (which lists build the kernels), the three together on main,
# and the lines of ci.yml that join them.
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
check "docs/GUIDE.md payload/big.c" "a push lists all three commits since the base (past the clone's depth)" push "$A"
for args in "push" "push 0000000000000000000000000000000000000000" "push 1234567890123456789012345678901234567890"; do
    # no base, all zeros, one that origin does not have
    eval "check '' \"no list: \$args\" $args"
done
# a base that is not a commit id never reaches git (it would be read as an option)
check "" "no list: a base that is not a commit id" push "--upload-pack=touch $work/ran-by-git"
if [ -e "$work/ran-by-git" ]; then echo "  FAIL a base that is not a commit id was handed to git"; fail=1; fi
push "$C"
check "docs/BIG.md payload/big.c" "a rename lists the old path and the new" push "$B"
check "" "a push that changes nothing lists nothing" push "$C"

# a name with other letters than ASCII is listed as it is: git would quote it, and no rule knows it then
accent=build/kernel6/$(printf 'caff\303\250').c
echo x > "$src/$accent"
U=$(commit accent)
push "$U"
check "$accent" "a name with an accent" push "$C"
rm "$src/$accent"; commit accent-gone >/dev/null
C=$(git -C "$src" rev-parse HEAD)

# a pull request: the checkout is the merge into main, main its first parent
# (main moves on after the branch: its own change is not part of the list)
git -C "$src" checkout -q -b feature "$C"
echo 'int c;' > "$src/payload/new.c"; commit feature >/dev/null
git -C "$src" checkout -q main
echo d >> "$src/docs/GUIDE.md"; commit main-moves-on >/dev/null
git -C "$src" merge -q --no-ff feature -m merge
push "$(git -C "$src" rev-parse HEAD)"
check "payload/new.c" "a pull request lists its change against main" pull_request ""

# .github/scripts/kernel_changed.sh: the kernels build for a kernel source, and for an empty list
KERNEL="$(cd "$(dirname "$0")/.." && pwd)/.github/scripts/kernel_changed.sh"
kcheck() {
    want=$1; label=$2; shift 2
    got=$(printf '%s\n' "$@" | sh "$KERNEL" 2>/dev/null)
    if [ "$got" = "$want" ]; then echo "  ok   kernels: $label"; else echo "  FAIL kernels: $label: got '$got', want '$want'"; fail=1; fi
}
kcheck true  "an empty list builds them (nothing to compare)" ""
kcheck false "docs and firmware sources do not" docs/GUIDE.md payload/big.c
for source in build/kernel6/k.c build/kernel6_remote/drivers/d.c build/build_kernel6.sh build/build_kernel6_remote.sh \
    build/build_rootfs6.sh build/build_rootfs6_remote.sh build/build_busybox.sh build/build_minimal_dropbear.sh \
    build/build_wpa_supplicant.sh build/build_bluez_tools.sh build/build_e2fsprogs.sh \
    payload/source/flash_image.c payload/source/flash_image.h build/check_fallback_modules.py \
    build/uboot_ng/patches/0001-x.patch build/build_uboot_ng.sh remote/boot-logo/harmony-ng-boot-mark.rgb565; do
    kcheck true "$source, among other files" docs/GUIDE.md "$source" payload/big.c
done
kcheck false "other files under build/, and the same names elsewhere" build/compile_all.sh build/kernel6.txt docs/build/kernel6/k.c tools/build/build_busybox.sh build/build_busybox.sh.orig
kcheck false "the files next to the logos, which no build takes" remote/boot-logo/README.md remote/boot-logo/harmony-ng-boot-mark.png

# .github/scripts/last_green.sh: asks for the newest push run of ci.yml on main that succeeded. A
# stand-in gh records its arguments and answers with $GH_JSON, which it passes through the --jq
# program of the script (needs jq; without it only the arguments, a failing gh and the cases that
# must not call gh are checked).
LAST_GREEN="$(cd "$(dirname "$0")/.." && pwd)/.github/scripts/last_green.sh"
mkdir -p "$work/bin"
cat > "$work/bin/gh" <<'GH'
#!/bin/sh
printf '%s\n' "$*" >> "$GH_LOG"
if [ "${GH_RC:-0}" -ne 0 ]; then echo "partial answer"; exit "$GH_RC"; fi
prog=""
while [ $# -gt 0 ]; do [ "$1" != "--jq" ] || prog=$2; shift; done
printf '%s' "$GH_JSON" | jq -r "$prog"
GH
chmod +x "$work/bin/gh"
# last_green <json> <gh exit status> <args...>
last_green() {
    json=$1; ghrc=$2; shift 2
    GH_JSON=$json GH_RC=$ghrc GH_LOG="$work/gh.log" PATH="$work/bin:$PATH" sh "$LAST_GREEN" "$@" 2>/dev/null
}
# gcheck <want> <label> <json> <gh exit status> <args...>
gcheck() {
    want=$1; label=$2; shift 2
    got=$(last_green "$@"); rc=$?
    if [ "$rc" -eq 0 ] && [ "$got" = "$want" ]; then echo "  ok   last green: $label"; else echo "  FAIL last green: $label: got '$got' (rc $rc), want '$want'"; fail=1; fi
}
green="[{\"headSha\":\"$A\"}]"
if command -v jq >/dev/null 2>&1; then
    gcheck "$A" "the commit of the run" "$green" 0 push o/r
    gcheck "" "no run that succeeded" '[]' 0 push o/r

    # The three scripts together. main: K changes a kernel, its run is replaced while it waits by
    # the one of the docs-only merge M; the last run that passed is the one of G, before them.
    G=$(git -C "$src" rev-parse HEAD)
    echo k2 >> "$src/build/kernel6/k.c"; K=$(commit kernel)
    echo e >> "$src/docs/GUIDE.md"; M=$(commit docs3)
    CODE="$(cd "$(dirname "$0")/.." && pwd)/.github/scripts/code_changed.sh"
    # mcheck <want: code kernel> <label> <gh answer>: what the run of the checked out commit does
    mcheck() {
        want=$1; label=$2
        base=$(last_green "$3" 0 push o/r)
        got=$(cd "$work/co" && mkdir -p tests && sh "$SCRIPT" push "$base" 2>/dev/null > "$work/list"
            echo "$(sh "$CODE" < "$work/list" 2>/dev/null) $(sh "$KERNEL" < "$work/list" 2>/dev/null)")
        if [ "$got" = "$want" ]; then echo "  ok   main: $label"; else echo "  FAIL main: $label: tests and kernels '$got', want '$want'"; fail=1; fi
    }
    push "$M"
    mcheck "true true" "a docs-only merge after a replaced kernel change runs the tests and builds the kernels" "[{\"headSha\":\"$G\"}]"
    mcheck "false false" "the same merge after a green run of the kernel change skips both" "[{\"headSha\":\"$K\"}]"
    mcheck "true true" "no green run known: everything runs" '[]'
else
    echo "  skip last green: the answers of gh (no jq on this machine)"
fi
gcheck "" "gh fails: unknown" "$green" 1 push o/r
if grep -q "^run list --repo o/r --workflow ci.yml --event push --branch main --status success --limit 1 " "$work/gh.log"; then
    echo "  ok   last green: asks for the newest push run of ci.yml on main that succeeded"
else
    echo "  FAIL last green: gh was asked '$(tail -n 1 "$work/gh.log")'"; fail=1
fi
: > "$work/gh.log"
gcheck "" "a pull request needs none" "$green" 0 pull_request o/r
if [ -s "$work/gh.log" ]; then echo "  FAIL last green: gh was called without a push"; fail=1; fi

# ci.yml: the list runs from the answer of last_green.sh, and both checks read it
ci="$(cd "$(dirname "$0")/.." && pwd)/.github/workflows/ci.yml"
# shellcheck disable=SC2016 # the $ names are the workflow's, matched as text
if grep -qF 'base=$(sh .github/scripts/last_green.sh "$EVENT" "$REPO")' "$ci" &&
    grep -qF 'changed_files.sh "$EVENT" "$base" > "$RUNNER_TEMP/changed.txt"' "$ci" &&
    grep -qF 'code_changed.sh < "$RUNNER_TEMP/changed.txt"' "$ci" &&
    grep -qF 'kernel_changed.sh < "$RUNNER_TEMP/changed.txt"' "$ci"; then
    echo "  ok   ci.yml: the docs-only skip and the kernel check read the list since the last green run"
else
    echo "  FAIL ci.yml: the docs-only skip or the kernel check reads the wrong list"; fail=1
fi

[ "$fail" -eq 0 ] && echo "test_ci_changed_files: all checks passed"
exit "$fail"
