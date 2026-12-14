/**
 * The Hub the app chose, kept apart from shell.ts so screens of the Hub's own build can ask
 * "inside the app?" without pulling in the app's transport code.
 */

/** localStorage key of the chosen Hub's origin; app/shell/src/lib.rs clears it ("Switch Hub…"). */
export const SHELL_HUB_KEY = 'hng.shell.hub';

export function isTauriShell(): boolean {
  return typeof window !== 'undefined' && '__TAURI_INTERNALS__' in window;
}

export function savedHubOrigin(): string | null {
  try {
    return localStorage.getItem(SHELL_HUB_KEY);
  } catch {
    return null;
  }
}

export function saveHubOrigin(origin: string): void {
  localStorage.setItem(SHELL_HUB_KEY, origin);
}

export function forgetHubOrigin(): void {
  localStorage.removeItem(SHELL_HUB_KEY);
}
