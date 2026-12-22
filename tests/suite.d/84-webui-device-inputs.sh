# Legacy web UI, device inputs table (docs/API.md 3.2): rows, read-only Home Assistant list, the
# checks before a save, the form post and the device mapper. Skipped when node is not installed.
echo "[-] Running web UI device inputs tests..."
if command -v node >/dev/null 2>&1; then
    node "$SCRIPT_DIR/test_webui_device_inputs.mjs"
else
    echo "    (node not found, test_webui_device_inputs.mjs skipped)"
fi
