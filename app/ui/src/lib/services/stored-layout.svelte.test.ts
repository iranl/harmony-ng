import { flushSync } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { configHub } from '../../test/harness/config-hub.svelte';
import { holdNextCall } from '../../test/mock-hub-http';
import type { RemoteLayout, RemoteLayouts } from './remote-layouts';
import { followStoredLayout, type StoredLayout } from './stored-layout.svelte';

const KEY = 'activity_1';
const layout = (label: string): RemoteLayout => ({
  grid: [{ deviceId: '1', command: 'Mute', label }],
});

let destroy: (() => void) | undefined;

afterEach(() => {
  destroy?.();
  destroy = undefined;
});

/** An editor of activity 1's layout, opened on "A", on a Hub whose file the test writes. */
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
  const editor = $state({ busy: false });
  const show = vi.fn<(shown: RemoteLayout | undefined) => void>();
  let stored!: StoredLayout;
  destroy = $effect.root(() => {
    stored = followStoredLayout({
      http: http as unknown as Parameters<typeof followStoredLayout>[0]['http'],
      key: () => KEY,
      busy: () => editor.busy,
      show,
      hub,
    });
  });
  stored.load();
  await vi.waitFor(() => expect(show).toHaveBeenCalledOnce());
  /** Another client's save, which the Hub names. */
  const changed = async (layouts: Record<string, RemoteLayout>) => {
    file = { layouts };
    const reads = http.get.mock.calls.length;
    hub.push('remote_layouts');
    await vi.waitFor(() => expect(http.get.mock.calls.length).toBeGreaterThan(reads));
    await settle();
  };
  return { http, hub, editor, show, stored, changed };
}

/** Lets the answers on their way come in, and what follows them run. */
async function settle(): Promise<void> {
  await new Promise((done) => setTimeout(done));
  flushSync();
}

describe('followStoredLayout', () => {
  it('shows a change made elsewhere while the editor is free', async () => {
    const { show, stored, changed } = await open();
    await changed({ [KEY]: layout('B') });

    expect(show).toHaveBeenLastCalledWith(layout('B'));
    expect(stored.opened).toEqual(layout('B'));
    expect(stored.changedElsewhere).toBe(false);
  });

  it('holds it while the editor is busy, and shows it once free', async () => {
    const { editor, show, stored, changed } = await open();
    editor.busy = true;
    await changed({ [KEY]: layout('B') });
    expect(stored.changedElsewhere).toBe(true);
    expect(stored.opened).toEqual(layout('A'));
    expect(show).toHaveBeenCalledOnce();

    editor.busy = false;
    flushSync();
    expect(show).toHaveBeenLastCalledWith(layout('B'));
    expect(stored.changedElsewhere).toBe(false);
  });

  it('forgets a change that was taken back', async () => {
    const { editor, stored, changed } = await open();
    editor.busy = true;
    await changed({ [KEY]: layout('B') });
    await changed({ [KEY]: layout('A') });
    expect(stored.changedElsewhere).toBe(false);
  });

  it('says nothing of another layout, nor of its own save', async () => {
    const { http, hub, editor, show, stored, changed } = await open();
    editor.busy = true;
    await changed({ [KEY]: layout('A'), activity_2: layout('Z') });
    expect(stored.changedElsewhere).toBe(false);

    // The Hub names the file before it answers the save that wrote it.
    const answer = holdNextCall(http.post);
    const saved = stored.save(layout('C'));
    await vi.waitFor(() => expect(http.post).toHaveBeenCalledOnce());
    hub.push('remote_layouts');
    await settle();
    expect(stored.changedElsewhere).toBe(false);
    answer();
    await expect(saved).resolves.toBe(true);
    await settle();
    expect(stored.changedElsewhere).toBe(false);
    expect(stored.opened).toEqual(layout('C'));
    expect(show).toHaveBeenCalledOnce();
  });

  it('keeps why the layout could not be read, until it is', async () => {
    const { http, show, stored } = await open();
    http.get.mockRejectedValueOnce(new Error('500'));
    stored.load();
    await settle();
    expect(stored.loadError).toBe('500');

    stored.load();
    await settle();
    expect(stored.loadError).toBeNull();
    expect(show).toHaveBeenCalledTimes(2);
  });
});
