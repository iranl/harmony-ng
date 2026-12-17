import { flushSync } from 'svelte';
import { afterEach, describe, expect, it, vi, type Mock } from 'vitest';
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
  // Each read answers with its number; show() records what the form shows.
  const read: Mock<() => Promise<number>> = vi.fn(async () => read.mock.calls.length);
  const show = vi.fn<(read: number) => void | false>();
  let changes!: ConfigChanges;
  destroy = $effect.root(() => {
    changes = followConfigChanges({
      files: ['devices'],
      dirty: () => form.dirty,
      read,
      show,
      hub,
    });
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
  return { hub, form, read, show, changes, push, markStale };
}

/**
 * Holds the next read until `release()`, which resolves once its answer was handled; with a
 * `failure`, the read rejects with it.
 */
function holdRead(read: Mock<() => Promise<number>>) {
  let open!: (failure?: Error) => void;
  const held = new Promise<Error | undefined>((done) => (open = done));
  let answered: Promise<number> = Promise.resolve(0);
  read.mockImplementationOnce(() => {
    answered = held.then((failure) => {
      if (failure) throw failure;
      return read.mock.calls.length;
    });
    return answered;
  });
  return {
    async release(failure?: Error): Promise<void> {
      open(failure);
      await answered.catch(() => undefined);
      await Promise.resolve();
    },
  };
}

describe('followConfigChanges', () => {
  it('leaves alone the change the screen opened after', () => {
    const { read, changes } = follow(configChangedFixture);

    expect(read).not.toHaveBeenCalled();
    expect(changes.changedElsewhere).toBe(false);
  });

  it('reloads a form without unsaved changes at once', async () => {
    const { read, show, changes, push } = follow();

    push(configChangedFixture);

    expect(read).toHaveBeenCalledTimes(1);
    await vi.waitFor(() => expect(show).toHaveBeenCalledWith(1));
    expect(changes.changedElsewhere).toBe(false);
  });

  it('ignores the files the screen does not show', () => {
    const { read, form, changes, push } = follow();
    form.dirty = true;

    push(configChangedMultipleFixture);

    expect(read).not.toHaveBeenCalled();
    expect(changes.changedElsewhere).toBe(false);
  });

  it('waits while the form has unsaved changes, then reloads once it is clean', () => {
    const { read, form, changes, push } = follow();
    form.dirty = true;

    push(configChangedFixture);
    expect(read).not.toHaveBeenCalled();
    expect(changes.changedElsewhere).toBe(true);

    form.dirty = false;
    flushSync();
    expect(read).toHaveBeenCalledTimes(1);
    expect(changes.changedElsewhere).toBe(false);
  });

  it('reloads over the unsaved changes when the user asks', async () => {
    const { read, show, form, changes, push } = follow();
    form.dirty = true;
    push(configChangedFixture);

    await changes.reload();

    expect(read).toHaveBeenCalledTimes(1);
    expect(show).toHaveBeenCalledWith(1);
    expect(changes.changedElsewhere).toBe(false);
  });

  it('keeps an edit made while the change is read, then reloads once the form is clean', async () => {
    const { read, show, form, changes, push } = follow();
    const answer = holdRead(read);

    push(configChangedFixture);
    form.dirty = true;
    flushSync();
    await answer.release();

    expect(show).not.toHaveBeenCalled();
    expect(changes.changedElsewhere).toBe(true);

    form.dirty = false;
    flushSync();
    expect(read).toHaveBeenCalledTimes(2);
    await vi.waitFor(() => expect(show).toHaveBeenCalledWith(2));
    expect(changes.changedElsewhere).toBe(false);
  });

  it('keeps saying so when the read fails after an edit, and reloads once the form is clean', async () => {
    const { read, show, form, changes, push } = follow();
    const answer = holdRead(read);

    push(configChangedFixture);
    form.dirty = true;
    flushSync();
    await answer.release(new Error('unreachable'));

    expect(show).not.toHaveBeenCalled();
    expect(changes.changedElsewhere).toBe(true);
    expect(read).toHaveBeenCalledTimes(1);

    form.dirty = false;
    flushSync();
    expect(read).toHaveBeenCalledTimes(2);
    await vi.waitFor(() => expect(show).toHaveBeenCalledWith(2));
  });

  it('keeps saying so when a reload asked over unsaved changes fails', async () => {
    const { read, form, changes, push } = follow();
    form.dirty = true;
    push(configChangedFixture);
    read.mockRejectedValueOnce(new Error('unreachable'));

    await expect(changes.reload()).rejects.toThrow('unreachable');

    expect(changes.changedElsewhere).toBe(true);
  });

  it('keeps a stale file stale when the screen does not show what was read', async () => {
    const { hub, read, show, markStale } = follow();
    show.mockReturnValueOnce(false);

    markStale(['devices']);

    expect(read).toHaveBeenCalledTimes(1);
    await vi.waitFor(() => expect(show).toHaveBeenCalledWith(1));
    expect(hub.markFresh).not.toHaveBeenCalled();
    expect(hub.staleFiles).toEqual(['devices']);
  });

  it('shows only the last of two changes read one after the other', async () => {
    const { read, show, push } = follow();
    const first = holdRead(read);

    push(configChangedFixture);
    push(configChangedFixture);
    expect(read).toHaveBeenCalledTimes(2);
    await vi.waitFor(() => expect(show).toHaveBeenCalledWith(2));
    await first.release();

    expect(show).toHaveBeenCalledTimes(1);
  });

  it('drops a change waiting for the form once the screen is gone', () => {
    const { read, form, changes, push } = follow();
    form.dirty = true;
    push(configChangedFixture);
    expect(changes.changedElsewhere).toBe(true);

    destroy?.();
    destroy = undefined;
    form.dirty = false;
    flushSync();

    expect(read).not.toHaveBeenCalled();
  });

  it('reloads a clean form when a file goes stale, then marks only that file fresh', async () => {
    const { hub, read, markStale } = follow();

    markStale(['devices', 'settings']);

    expect(read).toHaveBeenCalledTimes(1);
    await vi.waitFor(() => expect(hub.markFresh).toHaveBeenCalledWith(['devices']));
    expect(hub.staleFiles).toEqual(['settings']);
  });

  it('keeps a stale file stale while an edit made during its read waits', async () => {
    const { hub, read, form, markStale } = follow();
    const answer = holdRead(read);

    markStale(['devices']);
    form.dirty = true;
    flushSync();
    await answer.release();

    expect(hub.markFresh).not.toHaveBeenCalled();
    expect(hub.staleFiles).toEqual(['devices']);
  });

  it('waits on a stale file while the form has unsaved changes', async () => {
    const { hub, read, form, changes, markStale } = follow();
    form.dirty = true;

    markStale(['devices']);
    expect(read).not.toHaveBeenCalled();
    expect(changes.changedElsewhere).toBe(true);

    form.dirty = false;
    flushSync();
    expect(read).toHaveBeenCalledTimes(1);
    await vi.waitFor(() => expect(hub.staleFiles).toEqual([]));
  });

  it('leaves stale the files the screen does not show', () => {
    const { hub, read, markStale } = follow();

    markStale(['settings']);

    expect(read).not.toHaveBeenCalled();
    expect(hub.markFresh).not.toHaveBeenCalled();
    expect(hub.staleFiles).toEqual(['settings']);
  });

  it('reads again a file already stale when the screen opens', async () => {
    const { hub, read } = follow(null, ['devices']);

    expect(read).toHaveBeenCalledTimes(1);
    await vi.waitFor(() => expect(hub.staleFiles).toEqual([]));
  });

  it('keeps the files stale when the read fails', async () => {
    const { hub, read, show, markStale } = follow();
    read.mockRejectedValueOnce(new Error('unreachable'));

    markStale(['devices']);
    await Promise.resolve();

    expect(read).toHaveBeenCalledTimes(1);
    expect(show).not.toHaveBeenCalled();
    expect(hub.markFresh).not.toHaveBeenCalled();
    expect(hub.staleFiles).toEqual(['devices']);
  });
});
