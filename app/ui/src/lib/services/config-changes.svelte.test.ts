import { flushSync } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import {
  configChangedFixture,
  configChangedMultipleFixture,
} from '../../test/fixtures/configChanged';
import { followConfigChanges, type ConfigChanges } from './config-changes.svelte';
import type { ConfigChangedEvent, ConfigFileName } from './types';

let destroy: (() => void) | undefined;

afterEach(() => {
  destroy?.();
  destroy = undefined;
});

/** A screen showing the devices file, with a form whose unsaved state the test sets. */
function follow(initial: ConfigChangedEvent | null = null, stale: ConfigFileName[] = []) {
  const hub = $state({
    configChanged: initial,
    staleFiles: stale,
    markFresh: vi.fn((files: readonly ConfigFileName[]) => {
      hub.staleFiles = hub.staleFiles.filter((file) => !files.includes(file));
    }),
  });
  const form = $state({ dirty: false });
  const reload = vi.fn<() => Promise<void>>(async () => {});
  let changes!: ConfigChanges;
  destroy = $effect.root(() => {
    changes = followConfigChanges({ files: ['devices'], dirty: () => form.dirty, reload, hub });
  });
  flushSync();
  const push = (event: ConfigChangedEvent): void => {
    hub.configChanged = { ...event };
    flushSync();
  };
  const markStale = (files: ConfigFileName[]): void => {
    hub.staleFiles = files;
    flushSync();
  };
  return { hub, form, reload, changes, push, markStale };
}

describe('followConfigChanges', () => {
  it('leaves alone the change the screen opened after', () => {
    const { reload, changes } = follow(configChangedFixture);

    expect(reload).not.toHaveBeenCalled();
    expect(changes.changedElsewhere).toBe(false);
  });

  it('reloads a form without unsaved changes at once', () => {
    const { reload, changes, push } = follow();

    push(configChangedFixture);

    expect(reload).toHaveBeenCalledTimes(1);
    expect(changes.changedElsewhere).toBe(false);
  });

  it('ignores the files the screen does not show', () => {
    const { reload, form, changes, push } = follow();
    form.dirty = true;

    push(configChangedMultipleFixture);

    expect(reload).not.toHaveBeenCalled();
    expect(changes.changedElsewhere).toBe(false);
  });

  it('waits while the form has unsaved changes, then reloads once it is clean', () => {
    const { reload, form, changes, push } = follow();
    form.dirty = true;

    push(configChangedFixture);
    expect(reload).not.toHaveBeenCalled();
    expect(changes.changedElsewhere).toBe(true);

    form.dirty = false;
    flushSync();
    expect(reload).toHaveBeenCalledTimes(1);
    expect(changes.changedElsewhere).toBe(false);
  });

  it('reloads over the unsaved changes when the user asks', async () => {
    const { reload, form, changes, push } = follow();
    form.dirty = true;
    push(configChangedFixture);

    await changes.reload();

    expect(reload).toHaveBeenCalledTimes(1);
    expect(changes.changedElsewhere).toBe(false);
  });

  it('reloads a clean form when a file goes stale, then marks only that file fresh', async () => {
    const { hub, reload, markStale } = follow();

    markStale(['devices', 'settings']);

    expect(reload).toHaveBeenCalledTimes(1);
    await vi.waitFor(() => expect(hub.markFresh).toHaveBeenCalledWith(['devices']));
    expect(hub.staleFiles).toEqual(['settings']);
  });

  it('waits on a stale file while the form has unsaved changes', async () => {
    const { hub, reload, form, changes, markStale } = follow();
    form.dirty = true;

    markStale(['devices']);
    expect(reload).not.toHaveBeenCalled();
    expect(changes.changedElsewhere).toBe(true);

    form.dirty = false;
    flushSync();
    expect(reload).toHaveBeenCalledTimes(1);
    await vi.waitFor(() => expect(hub.staleFiles).toEqual([]));
  });

  it('leaves stale the files the screen does not show', () => {
    const { hub, reload, markStale } = follow();

    markStale(['settings']);

    expect(reload).not.toHaveBeenCalled();
    expect(hub.markFresh).not.toHaveBeenCalled();
    expect(hub.staleFiles).toEqual(['settings']);
  });

  it('reads again a file already stale when the screen opens', async () => {
    const { hub, reload } = follow(null, ['devices']);

    expect(reload).toHaveBeenCalledTimes(1);
    await vi.waitFor(() => expect(hub.staleFiles).toEqual([]));
  });

  it('keeps the files stale when the reload fails', async () => {
    const { hub, reload, markStale } = follow();
    reload.mockRejectedValueOnce(new Error('unreachable'));

    markStale(['devices']);
    await Promise.resolve();

    expect(reload).toHaveBeenCalledTimes(1);
    expect(hub.markFresh).not.toHaveBeenCalled();
    expect(hub.staleFiles).toEqual(['devices']);
  });
});
