import { untrack } from 'svelte';
import { errorMessage } from '../util/errors';
import { followConfigChanges } from './config-changes.svelte';
import type { HubHttpClient } from './http';
import { getHub, type HubStore } from './hub.svelte';
import { getRemoteLayouts, saveRemoteLayout, type RemoteLayout } from './remote-layouts';

export interface StoredLayoutOptions {
  readonly http: Pick<HubHttpClient, 'get' | 'post'>;
  /** The layout's name in the file, as `layoutKey()` gives it. */
  readonly key: () => string;
  /** Whether the editor holds something a reload would drop: unsaved changes, an open sheet. */
  readonly busy: () => boolean;
  /** Puts the Hub's layout in the editor. */
  readonly show: (layout: RemoteLayout | undefined) => void;
  readonly hub?: Pick<HubStore, 'configChanged' | 'staleFiles' | 'markFresh'>;
}

export interface StoredLayout {
  /** The layout the editor started from: the one last shown or saved. */
  readonly opened: RemoteLayout | undefined;
  /** True while the Hub holds another layout than `opened`, saved elsewhere. */
  readonly changedElsewhere: boolean;
  /** Why `load()` could not read the layout, until it is read. */
  readonly loadError: string | null;
  /** Shows the Hub's layout, dropping the editor's changes. */
  load(): void;
  /**
   * Saves `layout` (null for the default) and returns true. When the Hub's is no longer `opened`
   * nothing is sent: `changedElsewhere` is true, and false is returned, unless `replace` is set.
   */
  save(layout: RemoteLayout | null, replace?: boolean): Promise<boolean>;
}

const same = (a: RemoteLayout | undefined, b: RemoteLayout | undefined): boolean =>
  JSON.stringify(a) === JSON.stringify(b);

/**
 * One layout of the shared layouts file, as an editor holds it. A change of the file
 * (`remote_layouts` in `config_changed`, docs/API.md 10.10) is read at once and counts only when
 * it is to this layout, which its own save and those of the other layouts are not. It is shown
 * while the editor is not `busy`, and otherwise waits in `changedElsewhere`. `save()` compares
 * too, which is all there is on a Hub that does not name the file. Call it while the editor
 * initialises, then `load()`.
 */
export function followStoredLayout({
  http,
  key,
  busy,
  show,
  hub = getHub(),
}: StoredLayoutOptions): StoredLayout {
  let opened = $state.raw<RemoteLayout | undefined>();
  /** The Hub's layout as last read, while it is not `opened`. */
  let theirs = $state.raw<{ layout: RemoteLayout | undefined } | null>(null);
  let loadError = $state<string | null>(null);
  /** The next layout read is shown whatever the editor holds. */
  let loading = true;
  let saves = 0;
  let saving: Promise<unknown> = Promise.resolve();

  function take(layout: RemoteLayout | undefined): void {
    loading = false;
    loadError = null;
    theirs = null;
    opened = layout;
    show(layout);
  }

  const changes = followConfigChanges({
    files: ['remote_layouts'],
    // Always read: only the content says whether the change is to this layout.
    dirty: () => false,
    read: async () => {
      // Until a save has ended, its own layout would read as someone else's.
      await saving;
      const before = saves;
      try {
        const { layouts } = await getRemoteLayouts(http);
        return { before, layout: layouts?.[key()] };
      } catch (error) {
        if (loading) loadError = errorMessage(error);
        throw error;
      }
    },
    show: ({ before, layout }) => {
      if (loading) take(layout);
      // Read before a save that ended since: that save compared by itself.
      else if (before === saves) theirs = same(layout, opened) ? null : { layout };
    },
    hub,
  });

  $effect(() => {
    const found = theirs;
    if (found && !busy()) untrack(() => take(found.layout));
  });

  async function send(layout: RemoteLayout | null, replace: boolean): Promise<boolean> {
    const result = await saveRemoteLayout(http, key(), layout, (stored) => {
      if (replace || same(stored, opened)) return true;
      theirs = { layout: stored };
      return false;
    });
    if (!result) return false;
    opened = result.layouts?.[key()];
    theirs = null;
    return true;
  }

  return {
    get opened() {
      return opened;
    },
    get changedElsewhere() {
      return theirs !== null;
    },
    get loadError() {
      return loadError;
    },
    load() {
      loading = true;
      loadError = null;
      changes.reload().catch(() => undefined);
    },
    save(layout, replace = false) {
      saves++;
      const sent = send(layout, replace);
      saving = sent.catch(() => undefined);
      return sent;
    },
  };
}
