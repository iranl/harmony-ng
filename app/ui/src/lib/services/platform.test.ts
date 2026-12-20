import { afterEach, describe, expect, it, vi } from 'vitest';
import { nativeShell, servedByHub } from './platform';

describe('servedByHub', () => {
  afterEach(() => {
    delete (globalThis as Record<string, unknown>)['__TAURI_INTERNALS__'];
  });

  it('is true in a page the Hub served, false in a Tauri webview', () => {
    expect(servedByHub()).toBe(true);
    (globalThis as Record<string, unknown>)['__TAURI_INTERNALS__'] = {};
    expect(servedByHub()).toBe(false);
  });
});

describe('nativeShell', () => {
  afterEach(() => vi.unstubAllGlobals());

  it('is what the wrapped app put on the window, or null', () => {
    expect(nativeShell()).toBeNull();
    const shell = { allowHub: async () => {} };
    vi.stubGlobal('__HARMONY_NG_SHELL__', shell);
    expect(nativeShell()).toBe(shell);
  });
});
