import { errorMessage } from '../util/errors';
import { followConfigChanges } from './config-changes.svelte';
import type { HubHttpClient } from './http';
import { getHub, type HubStore } from './hub.svelte';
import { changeRemoteLayouts, getRemoteLayouts, type RemoteLayout } from './remote-layouts';

type Layouts = Record<string, RemoteLayout>;

export interface StoredLayoutsOptions {
  readonly http: Pick<HubHttpClient, 'get' | 'post'>;
  /** The names of the layouts the editor has unsaved changes to. */
  readonly edited: () => readonly string[];
  readonly hub?: Pick<HubStore, 'configChanged' | 'staleFiles' | 'markFresh'>;
}

export interface StoredLayouts {
  /**
   * The layouts the editor's changes are made on, by name; null until they are read. Those of the
   * Hub, but while one of the `edited` was changed elsewhere.
   */
  readonly layouts: Layouts | null;
  /** True while the Hub holds another version of an edited layout, saved elsewhere. */
  readonly changedElsewhere: boolean;
  /** Why `load()` could not read the layouts, until they are read. */
  readonly loadError: string | null;
  load(): void;
  /**
   * Saves the `changes`, leaves out the layouts `gone` names, and returns true. When one of those
   * it replaces was changed elsewhere nothing is sent: `changedElsewhere` is true, and false is
   * returned, unless `replace` is set.
   */
  save(changes: Layouts, gone: (name: string) => boolean, replace?: boolean): Promise<boolean>;
}

const same = (a: RemoteLayout | undefined, b: RemoteLayout | undefined): boolean =>
  JSON.stringify(a) === JSON.stringify(b);

/**
 * The shared layouts file, as an editor of some of its layouts holds it. A change of the file
 * (`remote_layouts` in `config_changed`, docs/API.md 10.10) is read at once and shown, unless it
 * is to a layout with unsaved changes: it then waits in `changedElsewhere`, until they are saved
 * or dropped. `save()` compares too, which is all there is on a Hub that does not name the file.
 * Call it while the editor initialises, then `load()`.
 */
export function followStoredLayouts({
  http,
  edited,
  hub = getHub(),
}: StoredLayoutsOptions): StoredLayouts {
  let opened = $state.raw<Layouts | null>(null);
  /** The Hub's layouts as last read, which wait while they conflict. */
  let theirs = $state.raw<Layouts | null>(null);
  let loadError = $state<string | null>(null);
  let saves = 0;
  let saving: Promise<unknown> = Promise.resolve();

  const conflicts = (mine: Layouts | null, other: Layouts, names: readonly string[]): boolean =>
    mine !== null && names.some((name) => !same(mine[name], other[name]));
  const changedElsewhere = $derived(theirs !== null && conflicts(opened, theirs, edited()));

  const changes = followConfigChanges({
    files: ['remote_layouts'],
    // Always read: only the content says whether the change is to a layout being edited.
    dirty: () => false,
    read: async () => {
      // Until a save has ended, its own layouts would read as someone else's.
      await saving;
      const before = saves;
      try {
        return { before, layouts: (await getRemoteLayouts(http)).layouts ?? {} };
      } catch (error) {
        if (!opened) loadError = errorMessage(error);
        throw error;
      }
    },
    show: ({ before, layouts }) => {
      // One read before a save that ended since is older: that save compared by itself.
      if (before === saves) theirs = layouts;
      loadError = null;
    },
    hub,
  });

  $effect.pre(() => {
    if (!theirs || changedElsewhere) return;
    opened = theirs;
    theirs = null;
  });

  async function send(
    changed: Layouts,
    gone: (name: string) => boolean,
    replace: boolean,
  ): Promise<boolean> {
    const result = await changeRemoteLayouts(http, (stored) => {
      if (!replace && conflicts(opened, stored, Object.keys(changed))) {
        theirs = stored;
        return null;
      }
      return Object.fromEntries(
        Object.entries({ ...stored, ...changed }).filter(([name]) => !gone(name)),
      );
    });
    if (!result) return false;
    opened = result;
    theirs = null;
    return true;
  }

  return {
    get layouts() {
      return opened;
    },
    get changedElsewhere() {
      return changedElsewhere;
    },
    get loadError() {
      return loadError;
    },
    load() {
      loadError = null;
      changes.reload().catch(() => undefined);
    },
    save(changed, gone, replace = false) {
      saves++;
      const sent = send(changed, gone, replace);
      saving = sent.catch(() => undefined);
      return sent;
    },
  };
}
