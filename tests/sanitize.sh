# AddressSanitizer and UndefinedBehaviorSanitizer for every C test of the suite: sourced by
# tests/run_mock_suite.sh when SUITE_SANITIZE=1, before the test groups. A new C test needs no
# line here: build_test adds the sanitizers, and any error they report ends the test.
#
# Only the C tests run: the Python, Node and shell tests are skipped (the normal suite has them);
# a Python helper that prepares files for a C test (a name without test_, or --fixture) still runs.
#
# The tests share most of their sources, so each source is compiled once per set of flags, on all
# CPUs, and the objects are kept for the tests that follow (for this run only).

SANITIZE_OBJ="$BUILD_DIR/sanitize_obj"
rm -rf "$SANITIZE_OBJ"
# -static-libasan: the runtime needs no LD_PRELOAD before libmock_hardware.so
SANITIZE_FLAGS=(-g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all)
export UBSAN_OPTIONS="print_stacktrace=1${UBSAN_OPTIONS:+:$UBSAN_OPTIONS}"

python3() { case "$1 ${2:-}" in *" --fixture") ;; */test_*.py" "*|"-c "*) return 0 ;; esac; command python3 "$@"; }
node() { :; }
sh() { case "${1:-}" in */test_*) ;; *) command sh "$@" ;; esac; }

build_test() {
    local arg out="" want="" dir src obj
    local cflags=() link=() objs=() todo=()
    case " $* " in *" -fsanitize=thread "*) gcc "$@" || exit 1; return ;; esac
    for arg in "$@"; do
        case "$want" in
            -o) out=$arg; want=""; continue ;;
            -include) cflags+=(-include "$arg"); want=""; continue ;;
        esac
        case "$arg" in
            -o|-include) want=$arg ;;
            *.c) objs+=("$arg") ;;
            -l*|-Wl,*|*.a) link+=("$arg") ;;
            *) cflags+=("$arg") ;;
        esac
    done
    # after the test's own flags, so these win; -w: the normal suite shows the warnings
    cflags+=(-w "${SANITIZE_FLAGS[@]}")
    dir="$SANITIZE_OBJ/$(printf '%s\n' "${cflags[@]}" | cksum | tr ' ' _)"
    mkdir -p "$dir"
    for arg in "${!objs[@]}"; do
        src=${objs[arg]}
        obj="$dir/${src//\//_}.o"
        objs[arg]=$obj
        [ -e "$obj" ] || todo+=("$src" "$obj")
    done
    if [ ${#todo[@]} -gt 0 ]; then
        # shellcheck disable=SC2016 # expanded by the inner bash: the flags, then a source and its object
        printf '%s\0' "${todo[@]}" | xargs -0 -n 2 -P "$(nproc)" \
            bash -c 'gcc "${@:1:$#-2}" -c "${@: -2:1}" -o "${@: -1}"' _ "${cflags[@]}" ||
            { echo "[-] A test did not compile with the sanitizers (gcc error above)"; exit 1; }
    fi
    gcc "${SANITIZE_FLAGS[@]}" -static-libasan "${objs[@]}" "${link[@]}" -pthread -o "$out" ||
        { echo "[-] A test did not link with the sanitizers (gcc error above)"; exit 1; }
    echo "[-] ASan + UBSan: $(basename "$out")"
}

# A run where the sanitizers report nothing because they are not there must not pass
sanitize_selfcheck() {
    local src="$BUILD_DIR/sanitize_selfcheck.c" bin="$BUILD_DIR/sanitize_selfcheck" error
    cat > "$src" <<'C'
#include <limits.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    volatile int n = INT_MAX;
    volatile char *p = malloc(4);
    if (argv[1][0] == 'u') n += argc;     /* undefined-behaviour sanitizer */
    if (argv[1][0] == 'a') p[argc + 2] = 1; /* address sanitizer */
    if (argv[1][0] != 'l') free((void *)p); /* leak check of the address sanitizer */
    p = NULL;
    return 0;
}
C
    build_test -o "$bin" "$src"
    "$bin" none || { echo "[-] The sanitizers refuse a correct program"; exit 1; }
    for error in undefined address leak; do
        if "$bin" "$error" x 2>/dev/null; then echo "[-] The sanitizers miss an error: $error"; exit 1; fi
    done
}
sanitize_selfcheck
