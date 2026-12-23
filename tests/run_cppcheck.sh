#!/bin/sh
# Static analysis of the project's C code with cppcheck: memory errors, leaks, uninitialised
# values, null pointers, undefined behaviour. Any finding fails. Not in a test group, as cppcheck
# is not a tool the tests need; .github/workflows/c-checks.yml runs it.
#
# A finding that is wrong: change the code when that also makes it clearer, else put
#   // cppcheck-suppress <id> ; why it is wrong
# on the line above it.
set -eu
cd "$(dirname "$0")/.."
command -v cppcheck >/dev/null 2>&1 || { echo "cppcheck not found (Debian, Ubuntu: apt-get install cppcheck)" >&2; exit 1; }
cppcheck --version

# unix32 is the word size of both devices. Not analysed: third-party files (cJSON, the stb headers,
# TweetNaCl, SheenBidi, NanoSVG), and harmony_ir.c and remote_simulator/host.c, where a macro (a
# kernel list, EM_JS) stops cppcheck.
# --library=posix knows open/close, sockets and threads; tests/cppcheck has BTstack's address type.
# nullPointerRedundantCheck: cppcheck does not know that cJSON_IsString(NULL) is false, so it
# reports the usual way this code reads an optional field.
# --max-configs=1: the code as the build sees it without -D options. Each further mix of #ifdefs is
# another pass, and cJSON.h alone has ten of them: 50 s instead of 7 for a file.
# legacyUninitvar: takes the buffer snprintf() writes to for one it reads.
# init.c walks a path that ends in a NUL; cppcheck takes the buffer's size for the only limit.
git ls-files 'payload/source/*.c' 'tools/*.c' 'build/kernel6/init.c' 'build/kernel6*/drivers/*.c' 'remote/*.c' |
    grep -v -e /vendor/ -e /cJSON.c -e /tweetnacl.c -e /harmony_ir.c -e /remote_simulator/host.c |
    cppcheck --file-list=- --enable=warning --std=c11 --platform=unix32 --library=posix -j "$(nproc)" \
        --suppress='*:*/stb_*.h' --suppress='*:*/nanosvg*.h' --suppress=nullPointerRedundantCheck \
        --suppress=legacyUninitvar \
        --suppress=arrayIndexOutOfBounds:build/kernel6/init.c --suppress=arrayIndexThenCheck:build/kernel6/init.c \
        --max-configs=1 --suppress=toomanyconfigs \
        -Itests/cppcheck -Ipayload/source -Ipayload/source/remote -Ipayload/source/hub_btstack \
        --inline-suppr --quiet --error-exitcode=1 --template='{file}:{line}: {severity}: {message} [{id}]'
echo "cppcheck: no findings"
