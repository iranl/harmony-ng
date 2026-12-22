import { untrack } from 'svelte';
import { getHub, type HubStore } from './hub.svelte';
import type { ConfigFileName } from './types';

export interface ConfigChangesOptions<T> {
  /** The config files the screen shows. */
  readonly files: readonly ConfigFileName[];
  /** Whether the screen's form has unsaved changes. */
  readonly dirty: () => boolean;
  /**
   * Reads the files again. When they cannot be read it shows the error itself and rejects: the
   * files then stay stale.
   */
  readonly read: () => Promise<T>;
  /**
   * Puts what `read` returned in the form; returns false when it no longer fits the screen
   * (another item opened meanwhile), and the files then stay stale.
   */
  readonly show: (read: T) => void | false;
  readonly hub?: Pick<HubStore, 'configChanged' | 'staleFiles' | 'markFresh'>;
}

export interface ConfigChanges {
  /** True while a change made on the Hub waits for the form's unsaved changes. */
  readonly changedElsewhere: boolean;
  /**
   * The screen's "Reload" action: reads the files again, dropping the unsaved changes. Rejects
   * as the `read` option does.
   */
  reload(): Promise<void>;
}

/**
 * Follows the Hub's changes to the files a screen edits (docs/UI_INVENTORY.md 19.04): a
 * `config_changed` naming one of them, or one of them in `staleFiles` (changed while the socket
 * was down). A change reloads the form at once while it has no unsaved changes. Otherwise the
 * reload waits, so the input is never overwritten: `changedElsewhere` turns true for the screen
 * to say so and offer `reload()` (docs/UI_DESIGN.md 10.2, Saves), and the reload runs by itself
 * once the form is clean again (saved or discarded). The same holds for an edit made while the
 * files are read: what was read is not shown, and the reload waits again, as it does when that
 * read fails. Only the last reload
 * started shows what it read. A reload that showed the files marks them fresh; a file already
 * stale when the screen opens is read again at once. Call it while the screen initialises.
 */
export function followConfigChanges<T>({
  files,
  dirty,
  read,
  show,
  hub = getHub(),
}: ConfigChangesOptions<T>): ConfigChanges {
  let waiting = $state(false);
  let reads = 0;
  // The last event from before the screen opened: its data are already what the screen read.
  const seen = hub.configChanged;
  const shown = (file: ConfigFileName): boolean => files.includes(file);

  /** Reads the files and shows them; unless `keepEdits` finds unsaved changes by then. */
  async function run(keepEdits: boolean): Promise<void> {
    waiting = false;
    const mine = ++reads;
    const stale = hub.staleFiles.filter(shown);
    let answer: T;
    try {
      answer = await read();
    } catch (error) {
      // The change is still not shown: the notice stays with the unsaved changes. No loop, the
      // reload runs again only once the form is clean.
      if (mine === reads && dirty()) waiting = true;
      throw error;
    }
    if (mine !== reads) return;
    if (keepEdits && dirty()) {
      waiting = true;
      return;
    }
    if (show(answer) !== false && stale.length > 0) hub.markFresh(stale);
  }

  $effect(() => {
    const event = hub.configChanged;
    if (event !== seen && event?.files.some(shown)) waiting = true;
  });

  $effect(() => {
    if (hub.staleFiles.some(shown)) waiting = true;
  });

  // Runs the waiting reload as soon as the form has no unsaved changes: at once if it had none.
  $effect(() => {
    if (!waiting || dirty()) return;
    // A failed reload already showed its error, and its files stay stale.
    untrack(() => run(true).catch(() => undefined));
  });

  return {
    get changedElsewhere() {
      return waiting;
    },
    reload: () => run(false),
  };
}
