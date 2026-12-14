#!/bin/bash
set -eu
cd "$(dirname "$0")"
cargo test --locked --offline
cargo build --locked --offline
swiftc -I include -parse-as-library -target "$(uname -m)-apple-macosx14.0" ../device-library/Sources/*.swift Fixture.swift target/debug/libhng_input_editor.a -o target/check-editor
target/check-editor fixture.json "$@"
