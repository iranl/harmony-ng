import { setLocale } from '@ui/lib/i18n/index.svelte';
import type { StepEvent } from './backend';
import {
  clock,
  measureDetail,
  measureValue,
  nextMeasure,
  rate,
  secondsLeft,
  stalledFor,
  type Measure,
  type Transfer,
} from './progress';

const MB = 1_000_000;

function counted(fields: Partial<StepEvent>, status: StepEvent['status'] = 'progress'): StepEvent {
  return { type: 'step', id: 'backup', status, message: 'Backup', ...fields };
}

/** The measure after counts of `done` bytes of `total`, one at each of `times` (in seconds). */
function transfer(total: number | null, counts: [seconds: number, done: number][]): Transfer {
  let measure: Measure | null = null;
  for (const [seconds, done] of counts) {
    const fields = total === null ? { done_bytes: done } : { done_bytes: done, total_bytes: total };
    measure = nextMeasure(measure, counted(fields), seconds * 1000);
  }
  if (measure?.kind !== 'transfer') throw new Error('not a transfer');
  return measure;
}

describe('progress', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('reads the rate over the counts of the last seconds, and the time left from it', () => {
    // 21 kB a second, as the Elite's first backup ran
    const backup = transfer(120 * MB, [
      [0, 0],
      [1, 21_000],
      [2, 42_000],
      [4, 84_000],
    ]);
    expect(rate(backup)).toBe(21_000);
    expect(secondsLeft(backup, 4000)).toBeCloseTo((120 * MB - 84_000) / 21_000);
    // counts older than the window no longer weigh: the transfer sped up
    const faster = transfer(10 * MB, [
      [0, 0],
      [1, 1000],
      [30, 30_000],
      [33, 330_000],
    ]);
    expect(rate(faster)).toBe(100_000);
  });

  it('gives no rate before the counts cover a few seconds', () => {
    const early = transfer(MB, [
      [0, 0],
      [1, 500_000],
    ]);
    expect(rate(early)).toBeNull();
    expect(secondsLeft(early, 1000)).toBeNull();
    expect(measureDetail(early, 1000)).toBe('0.5 of 1 MB');
  });

  it('says a transfer stalled once its count has not grown for a while, and then no time left', () => {
    const stuck = transfer(MB, [
      [0, 0],
      [5, 400_000],
      [10, 400_000],
    ]);
    expect(stalledFor(stuck, 19_000)).toBeNull();
    expect(stalledFor(stuck, 20_000)).toBe(15_000);
    expect(secondsLeft(stuck, 20_000)).toBeNull();
    expect(measureDetail(stuck, 20_000)).toBe('0.4 of 1 MB · no data for 15 sec');
    // once the count moves again
    const moving = nextMeasure(stuck, counted({ done_bytes: 500_000, total_bytes: MB }), 21_000);
    expect(moving?.kind === 'transfer' && stalledFor(moving, 21_000)).toBeNull();
    // an ended transfer never stalls
    expect(stalledFor(transfer(MB, [[0, MB]]), 60_000)).toBeNull();
  });

  it('shows the amount and the rate of a transfer whose total is unknown, never a percentage', () => {
    const unknown = transfer(null, [
      [0, 0],
      [4, 2 * MB],
    ]);
    expect(measureValue(unknown)).toBeNull();
    expect(secondsLeft(unknown, 4000)).toBeNull();
    expect(measureDetail(unknown, 4000)).toBe('2 MB · 500 kB/s');
  });

  it('starts again when a count goes back or the total changes: the next file, a retry', () => {
    const first = transfer(MB, [
      [0, 0],
      [5, 900_000],
    ]);
    const next = nextMeasure(first, counted({ done_bytes: 1000, total_bytes: MB }), 6000);
    expect(next).toEqual({
      kind: 'transfer',
      done: 1000,
      total: MB,
      samples: [{ time: 6000, done: 1000 }],
      movedAt: 6000,
    });
    const other = nextMeasure(first, counted({ done_bytes: 950_000, total_bytes: 2 * MB }), 6000);
    expect(other?.kind === 'transfer' && other.samples).toHaveLength(1);
  });

  it('ends with the step, and holds through a message without counts', () => {
    const going = transfer(MB, [[0, 10]]);
    expect(nextMeasure(going, counted({}), 1000)).toBe(going);
    for (const status of ['start', 'done', 'skipped', 'failed'] as const) {
      expect(nextMeasure(going, counted({}, status), 1000)).toBeNull();
    }
    // the old events, a percentage alone, have no measure
    expect(nextMeasure(null, counted({ percent: 40 }), 0)).toBeNull();
  });

  it('shows the whole line: percentage, amount, rate and time left', () => {
    const upload = transfer(43 * MB, [
      [0, 0],
      [100, 2.1 * MB],
      [866, 18.2 * MB],
    ]);
    // the counts of the last 20 s alone: here only the last one, so no rate yet
    expect(measureDetail(upload, 866_000)).toBe('18.2 of 43 MB');
    const steady = transfer(43 * MB, [
      [0, 18.2 * MB - 84_000],
      [4, 18.2 * MB],
    ]);
    expect(measureValue(steady)).toBe('42%');
    expect(measureDetail(steady, 4000)).toBe('18.2 of 43 MB · 21 kB/s · about 20 min left');
    const almost = transfer(MB, [
      [0, 0],
      [5, 900_000],
    ]);
    expect(measureDetail(almost, 5000)).toBe('0.9 of 1 MB · 180 kB/s · less than a minute left');
  });

  it('speaks the window’s language', async () => {
    await setLocale('fr');
    const steady = transfer(43 * MB, [
      [0, 18.2 * MB - 84_000],
      [4, 18.2 * MB],
    ]);
    // French puts no-break spaces between a number and its unit
    expect(measureDetail(steady, 4000).replace(/[\u00a0\u202f]/g, ' ')).toBe(
      '18,2 sur 43 Mo · 21 ko/s · environ 20 min restantes',
    );
  });

  it('shows a wait as its clock against its limit', () => {
    const boot = nextMeasure(null, counted({ elapsed_s: 125, limit_s: 600 }), 0);
    expect(boot).toEqual({ kind: 'wait', elapsed: 125, limit: 600 });
    expect(boot && measureValue(boot)).toBe('2:05 of at most 10:00');
    expect(boot && measureDetail(boot, 0)).toBe('');
    const open = nextMeasure(null, counted({ elapsed_s: 3725 }), 0);
    expect(open && measureValue(open)).toBe('1:02:05');
    expect(clock(59.9)).toBe('0:59');
  });
});
