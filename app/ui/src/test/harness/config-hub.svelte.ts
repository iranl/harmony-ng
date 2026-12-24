import { flushSync } from 'svelte';
import { vi } from 'vitest';
import type { HubStore } from '../../lib/services/hub.svelte';
import type { ConfigFileName } from '../../lib/services/types';

export type ConfigHub = Pick<
  HubStore,
  'configChanged' | 'configRevisions' | 'staleFiles' | 'markFresh' | 'rfStatus' | 'snapshot'
>;

/** The part of the Hub's store a screen that edits config files follows, as a test drives it. */
export function configHub(): ConfigHub & { push(...files: ConfigFileName[]): void } {
  let seq = 0;
  const hub = $state<ConfigHub>({
    configChanged: null,
    configRevisions: {},
    staleFiles: [],
    markFresh: vi.fn((files: readonly ConfigFileName[]) => {
      hub.staleFiles = hub.staleFiles.filter((file) => !files.includes(file));
    }),
    rfStatus: null,
    snapshot: null,
  });
  /** A `config_changed` naming `files` (docs/API.md 10.10), counted as `HubStore` counts it. */
  function push(...files: ConfigFileName[]): void {
    seq += 1;
    hub.configChanged = { type: 'config_changed', files, seq, ts: seq };
    const revisions = { ...hub.configRevisions };
    for (const file of files) revisions[file] = (revisions[file] ?? 0) + 1;
    hub.configRevisions = revisions;
    flushSync();
  }
  return Object.assign(hub, { push });
}
