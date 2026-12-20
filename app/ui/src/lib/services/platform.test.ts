import { afterEach, describe, expect, it, vi } from 'vitest';
import { canSearchHubs, nativeShell, servedByHub } from './platform';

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

describe('canSearchHubs', () => {
  afterEach(() => vi.unstubAllGlobals());

  it('is false only in a wrapped app that reaches the chosen Hubs and does not find them', () => {
    expect(canSearchHubs()).toBe(true);
    vi.stubGlobal('__HARMONY_NG_SHELL__', { allowHub: async () => {} });
    expect(canSearchHubs()).toBe(false);
    vi.stubGlobal('__HARMONY_NG_SHELL__', { allowHub: async () => {}, findHubs: async () => [] });
    expect(canSearchHubs()).toBe(true);
  });
});
