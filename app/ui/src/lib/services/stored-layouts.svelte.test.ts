import { flushSync } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { configHub } from '../../test/harness/config-hub.svelte';
import { holdNextCall } from '../../test/mock-hub-http';
import type { RemoteLayout, RemoteLayouts } from './remote-layouts';
import { followStoredLayouts, type StoredLayouts } from './stored-layouts.svelte';

const KEY = 'web_activity_1';
const layout = (label: string): RemoteLayout => ({
  grid: [{ deviceId: '1', command: 'Mute', label }],
});
const none = () => false;

let destroy: (() => void) | undefined;

afterEach(() => {
  destroy?.();
  destroy = undefined;
});

/** An editor opened on activity 1's layout "A", on a Hub whose file the test writes. */
async function open() {
  let file: RemoteLayouts = { layouts: { [KEY]: layout('A') } };
  const http = {
    get: vi.fn(async (): Promise<unknown> => structuredClone(file)),
    post: vi.fn(async (_path: string, body: unknown): Promise<unknown> => {
      file = structuredClone(body) as RemoteLayouts;
      return { ok: true };
    }),
  };
  const hub = configHub();
  const editor = $state<{ edited: string[] }>({ edited: [] });
  let stored!: StoredLayouts;
  destroy = $effect.root(() => {
    stored = followStoredLayouts({
      http: http as unknown as Parameters<typeof followStoredLayouts>[0]['http'],
      edited: () => editor.edited,
      hub,
    });
  });
  stored.load();
  await vi.waitFor(() => expect(stored.layouts).toEqual({ [KEY]: layout('A') }));
  /** Another client's save; the Hub names the file unless it is an older one. */
  const changed = async (layouts: Record<string, RemoteLayout>, named = true) => {
    file = { layouts };
    if (!named) return;
    const reads = http.get.mock.calls.length;
    hub.push('remote_layouts');
    await vi.waitFor(() => expect(http.get.mock.calls.length).toBeGreaterThan(reads));
    await settle();
  };
  return { http, hub, editor, stored, changed, file: () => file.layouts };
}

/** Lets the answers on their way come in, and what follows them run. */
async function settle(): Promise<void> {
  await new Promise((done) => setTimeout(done));
  flushSync();
}

describe('followStoredLayouts', () => {
  it('shows a change made elsewhere while nothing is edited', async () => {
    const { stored, changed } = await open();
    await changed({ [KEY]: layout('B') });

    expect(stored.layouts).toEqual({ [KEY]: layout('B') });
    expect(stored.changedElsewhere).toBe(false);
  });

  it('holds a change to an edited layout, and shows it once the edit is dropped', async () => {
    const { editor, stored, changed } = await open();
    editor.edited = [KEY];
    await changed({ [KEY]: layout('B') });
    expect(stored.changedElsewhere).toBe(true);
    expect(stored.layouts).toEqual({ [KEY]: layout('A') });

    editor.edited = [];
    flushSync();
    expect(stored.layouts).toEqual({ [KEY]: layout('B') });
    expect(stored.changedElsewhere).toBe(false);
  });

  it('forgets a change that was taken back, and says nothing of another layout', async () => {
    const { editor, stored, changed } = await open();
    editor.edited = [KEY];
    await changed({ [KEY]: layout('B') });
    await changed({ [KEY]: layout('A') });
    expect(stored.changedElsewhere).toBe(false);

    await changed({ [KEY]: layout('A'), activity_1: layout('Z') });
    expect(stored.changedElsewhere).toBe(false);
    expect(stored.layouts).toHaveProperty('activity_1');
  });

  it('says nothing of its own save, which the Hub names before it answers', async () => {
    const { http, hub, editor, stored } = await open();
    editor.edited = [KEY];
    const answer = holdNextCall(http.post);
    const saved = stored.save({ [KEY]: layout('C') }, none);
    await vi.waitFor(() => expect(http.post).toHaveBeenCalledOnce());
    hub.push('remote_layouts');
    await settle();
    expect(stored.changedElsewhere).toBe(false);
    answer();
    await expect(saved).resolves.toBe(true);
    await settle();
    expect(stored.changedElsewhere).toBe(false);
    expect(stored.layouts).toEqual({ [KEY]: layout('C') });
  });

  it('replaces what was saved elsewhere only when told to, on a Hub that does not say so', async () => {
    const { http, editor, stored, changed, file } = await open();
    editor.edited = [KEY];
    await changed({ [KEY]: layout('B'), activity_1: layout('Z') }, false);

    await expect(stored.save({ [KEY]: layout('C') }, none)).resolves.toBe(false);
    expect(http.post).not.toHaveBeenCalled();
    expect(stored.changedElsewhere).toBe(true);

    await expect(stored.save({ [KEY]: layout('C') }, none, true)).resolves.toBe(true);
    expect(file()).toEqual({ [KEY]: layout('C'), activity_1: layout('Z') });
    expect(stored.changedElsewhere).toBe(false);
  });

  it('leaves out the layouts of what is gone', async () => {
    const { stored, changed, file } = await open();
    await changed({ [KEY]: layout('A'), web_activity_9: layout('Old') });
    await stored.save({ [KEY]: layout('B') }, (name) => name === 'web_activity_9');
    expect(file()).toEqual({ [KEY]: layout('B') });
  });

  it('keeps why the layouts could not be read, until they are', async () => {
    const http = { get: vi.fn(async () => Promise.reject(new Error('500'))), post: vi.fn() };
    let stored!: StoredLayouts;
    destroy = $effect.root(() => {
      stored = followStoredLayouts({ http: http as never, edited: () => [], hub: configHub() });
    });
    stored.load();
    await settle();
    expect(stored.loadError).toBe('500');

    http.get.mockResolvedValueOnce({ layouts: {} } as never);
    stored.load();
    await settle();
    expect(stored.loadError).toBeNull();
    expect(stored.layouts).toEqual({});
  });
});
