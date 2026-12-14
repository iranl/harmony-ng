/**
 * Whether the page was served by a Hub. The wrapped apps (Tauri, docs/UI_DESIGN.md 15) load the
 * app from their own bundle: they have no Hub until the user adds one (docs/UI_DESIGN.md 7.7).
 * Tauri 2 puts `__TAURI_INTERNALS__` on the window of its webview.
 */
export function servedByHub(): boolean {
  return !('__TAURI_INTERNALS__' in globalThis);
}
