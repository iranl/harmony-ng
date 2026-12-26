#!/bin/sh
# Which tests check the documents of a change? Reads the changed paths, one per line, on stdin
# (the list of .github/scripts/changed_files.sh; run from the repository root) and prints the test
# files to run, one per line, for tests/run_docs_tests.sh.
#
# A document is docs/openapi.yaml, docs/index.html, a picture in docs/images or a Markdown file, except
# those that are no prose for the tests (under tests/, .github/, build/, scripts/, tools/).
# A test reads a document by naming it in quotes
# ("API.md", '.../API.md'); a name in a comment is a reference, not a read. So a new test that reads
# a document is found by itself, but not one that puts the name together or leaves the quotes out.
# Of a picture and of docs/index.html only the whole path counts: other folders have an icon.png too.
# - tests/test_release_bundle_docs.py follows the links of the documents in the release bundles: it
#   runs for every change under docs/ and of a Markdown file (each can be a link's target), and
#   for an empty list (nothing to compare).
# - The line "all" next to the tests when something that cannot run alone reads a document: a C test,
#   a suite part, a helper. Then the whole firmware suite has to run too (code_changed.sh).
links=tests/test_release_bundle_docs.py
list=$(cat)
[ -n "$list" ] || { echo "$links"; exit 0; }
printf '%s\n' "$list" | {
    found=""
    while IFS= read -r path; do
        case "$path" in
            docs/*|*.md) found="$found $links" ;;
        esac
        case "$path" in
            tests/*|.github/*|build/*|scripts/*|tools/*) continue ;;
            docs/openapi.yaml|*.md) name=${path##*/} ;;
            docs/index.html|docs/images/*) name=$path ;;
            *) continue ;;
        esac
        for reader in $(grep -rlF -e "\"$name\"" -e "'$name'" -e "/$name\"" -e "/$name'" tests); do
            # a name that is not plain never reaches a shell: everything runs instead
            if printf '%s\n' "$reader" | grep -qE '^tests/test_[A-Za-z0-9_]+\.(py|sh|mjs)$'; then
                echo "$path: read by $reader" >&2
                found="$found $reader"
            else
                echo "$path: read by $reader, which does not run alone" >&2
                found="$found all"
            fi
        done
    done
    [ -z "$found" ] || printf '%s\n' $found | LC_ALL=C sort -u
}
