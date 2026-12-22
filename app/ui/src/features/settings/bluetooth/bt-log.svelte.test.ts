import { describe, expect, it } from 'vitest';
import { btStatusFixture } from '../../../test/fixtures/btStatus';
import { BtLog } from './bt-log.svelte';

describe('BtLog', () => {
  it('logs the changes after the first status, newest first, and clears', () => {
    let now = 1000;
    const log = new BtLog(() => now);
    log.follow(btStatusFixture);
    expect(log.entries).toEqual([]);

    log.follow({ ...btStatusFixture, pairing: true });
    now = 2000;
    log.add({ key: 'bt.failed', params: { error: 'busy' } });

    expect(log.entries).toEqual([
      { id: 1, at: 2000, key: 'bt.failed', params: { error: 'busy' } },
      { id: 0, at: 1000, key: 'bt.log_pairing_on' },
    ]);
    log.clear();
    expect(log.entries).toEqual([]);
  });

  it('keeps the last 200 lines', () => {
    const log = new BtLog();
    for (let i = 0; i < 250; i++) log.add({ key: 'bt.log_started' });
    expect(log.entries).toHaveLength(200);
    expect(log.entries[0].id).toBe(249);
  });
});
