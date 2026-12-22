# Remote UI Iteration Rules

When modifying touchscreen remote UI code under `payload/source/remote/`:

1. Follow [`docs/FIRMWARE_UI_ITERATION_LOOP.md`](../../docs/FIRMWARE_UI_ITERATION_LOOP.md).
2. Run `node iterate.mjs --out <OUT_DIR>` from `tools/remote_simulator/` after edits to compile C firmware with cached themes, capture the contact sheet and `report.json` diffs, and assert real Hero device-row tap hit-testing.
3. Inspect the generated PNGs and `report.json` before committing; do not restart an active `server.mjs` between edits when hot-swap is enabled.
4. Run `node test.mjs` from `tools/remote_simulator/` and `git diff --check` before opening a pull request.
5. Do not commit proprietary product photos or generated files under `tools/remote_simulator/builds/`.
