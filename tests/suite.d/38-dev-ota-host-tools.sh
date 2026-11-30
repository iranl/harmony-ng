# Development builds over OTA (docs/DEV_BUILDS.md): the plan (base and platform from main, pinned
# commit, refusals), the publisher (allow-list, new manifest signed with the development key,
# version inside the binaries, versions only grow, retention). The workflow's own test needs PyYAML
# and runs in tests/suite.d/37-dev-ota.sh.
python3 "$SCRIPT_DIR/test_publish_dev_ota.py"
