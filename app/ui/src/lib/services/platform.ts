import type { FoundHub } from './hub-scan.svelte';

/**
 * Whether the page was served by a Hub. The wrapped apps (Tauri, docs/UI_DESIGN.md 15) load the
 * app from their own bundle: they have no Hub until the user adds one (docs/UI_DESIGN.md 7.7).
 * Tauri 2 puts `__TAURI_INTERNALS__` on the window of its webview.
 */
export function servedByHub(): boolean {
  return !('__TAURI_INTERNALS__' in globalThis);
}

/**
 * What a wrapped app can provide, as `__HARMONY_NG_SHELL__` on the window before this app starts.
 * One that reaches only the Hubs the user chose needs to know the address typed in the Hub form:
 * until the Hub is saved, nothing else tells it from the addresses the network scan asks. Such an
 * app has no scan of this kind: it finds the Hubs itself (`findHubs`), or the Hubs page and the
 * connect screen leave the search out.
 */
export interface NativeShell {
  /** Requests may go to this Hub's origin from now on. Resolves once they may, never rejects. */
  allowHub(url: string): Promise<void>;
  /**
   * The Hubs announced on the network (mDNS), asked of none of them. Rejects with the signal's
   * reason once it is aborted.
   */
  findHubs?(signal: AbortSignal): Promise<FoundHub[]>;
}

/** Null in a browser, and in a wrapped app that provides nothing. */
export function nativeShell(): NativeShell | null {
  return (globalThis as { __HARMONY_NG_SHELL__?: NativeShell }).__HARMONY_NG_SHELL__ ?? null;
}

/** Whether this app can look for Hubs: by the subnet scan, or as the wrapped app finds them. */
export function canSearchHubs(): boolean {
  const shell = nativeShell();
  return shell === null || shell.findHubs !== undefined;
}
