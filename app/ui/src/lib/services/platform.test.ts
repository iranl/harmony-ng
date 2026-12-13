import { afterEach, describe, expect, it } from 'vitest';
import { servedByHub } from './platform';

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
