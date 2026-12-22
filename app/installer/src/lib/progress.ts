/**
 * How far a step's long part has come, from the counts the installer sends with `progress`
 * (docs/INSTALL_HUB_EVENTS.md, Progress): a transfer's bytes, or a wait's seconds against its limit.
 * The rate and the time left are worked out here, from the counts and the time they arrive; none
 * is shown before the counts cover a few seconds, and none while the transfer has stalled.
 */
import { formatNumber } from '@ui/lib/i18n/index.svelte';
import type { StepEvent } from './backend';
import { ti } from './i18n/index.svelte';

/** A count of a transfer and when it arrived, in milliseconds. */
export interface Sample {
  time: number;
  done: number;
}

export interface Transfer {
  kind: 'transfer';
  done: number;
  /** Null when the installer does not know it. */
  total: number | null;
  /** The counts of the last {@link RATE_WINDOW}, oldest first: the rate is read from them. */
  samples: readonly Sample[];
  /** When the count last grew. */
  movedAt: number;
}

export interface Wait {
  kind: 'wait';
  elapsed: number;
  /** Null when the installer does not say how long it waits at most. */
  limit: number | null;
}

export type Measure = Transfer | Wait;

/** The counts a rate is read from: recent enough to follow a change of speed. */
export const RATE_WINDOW = 20_000;
/** A rate needs counts that cover this long: a single burst says nothing. */
export const RATE_SPAN = 3_000;
/** A transfer whose count has not grown for this long has stalled: no time left is shown. */
export const STALL = 15_000;

/**
 * The step's measure after `event`, which arrived at `now`. A transfer whose count goes back, or
 * whose total changes, starts again (the next file, a retry); a step's other states end it.
 */
export function nextMeasure(
  previous: Measure | null,
  event: StepEvent,
  now: number,
): Measure | null {
  if (event.status !== 'progress') return null;
  if (event.elapsed_s !== undefined) {
    return { kind: 'wait', elapsed: event.elapsed_s, limit: event.limit_s ?? null };
  }
  if (event.done_bytes === undefined) return previous; // a message alone: the count holds
  const done = event.done_bytes;
  const total = event.total_bytes ?? null;
  const going =
    previous?.kind === 'transfer' && previous.total === total && previous.done <= done
      ? previous
      : null;
  if (!going)
    return { kind: 'transfer', done, total, samples: [{ time: now, done }], movedAt: now };
  return {
    kind: 'transfer',
    done,
    total,
    samples: [
      ...going.samples.filter((sample) => now - sample.time <= RATE_WINDOW),
      { time: now, done },
    ],
    movedAt: done > going.done ? now : going.movedAt,
  };
}

/** Bytes a second over the recent counts, or null before they cover {@link RATE_SPAN}. */
export function rate(transfer: Transfer): number | null {
  const first = transfer.samples[0];
  const last = transfer.samples.at(-1);
  if (!first || !last || last.time - first.time < RATE_SPAN) return null;
  return ((last.done - first.done) * 1000) / (last.time - first.time);
}

/** Milliseconds since the count last grew, when that is {@link STALL} or more; else null. */
export function stalledFor(transfer: Transfer, now: number): number | null {
  const finished = transfer.total !== null && transfer.done >= transfer.total;
  const still = now - transfer.movedAt;
  return !finished && still >= STALL ? still : null;
}

/** Seconds left at the current rate, or null: no total, no rate yet, or stalled. */
export function secondsLeft(transfer: Transfer, now: number): number | null {
  const speed = rate(transfer);
  if (transfer.total === null || !speed || stalledFor(transfer, now) !== null) return null;
  return (transfer.total - transfer.done) / speed;
}

/** 0 to 100, rounded down as the installer rounds it; null without a total. */
export function percentOf(transfer: Transfer): number | null {
  if (!transfer.total) return null;
  return Math.min(100, Math.floor((transfer.done * 100) / transfer.total));
}

const UNITS = [
  ['byte', 1],
  ['kilobyte', 1e3],
  ['megabyte', 1e6],
  ['gigabyte', 1e9],
] as const;

/** The largest unit `bytes` holds one of, so 43 000 000 bytes read as 43 MB. */
function unitFor(bytes: number): (typeof UNITS)[number] {
  return UNITS.findLast(([, size]) => bytes >= size) ?? UNITS[0];
}

function inUnit(bytes: number, [unit, size]: (typeof UNITS)[number], perSecond = false): string {
  return formatNumber(bytes / size, {
    style: 'unit',
    unit: perSecond ? `${unit}-per-second` : unit,
    maximumFractionDigits: size === 1 ? 0 : 1,
  });
}

/** "18.2 of 43 MB", or "18.2 MB" without a total: both counts in the total's unit. */
function amount(transfer: Transfer): string {
  const unit = unitFor(transfer.total ?? transfer.done);
  if (transfer.total === null) return inUnit(transfer.done, unit);
  const done = formatNumber(transfer.done / unit[1], {
    maximumFractionDigits: unit[1] === 1 ? 0 : 1,
  });
  return ti('progress.amount', { done, total: inUnit(transfer.total, unit) });
}

/** A duration as "about 20 min", in minutes up to two hours, then in hours. */
function duration(seconds: number): string {
  if (seconds < 60) return formatNumber(Math.ceil(seconds), { style: 'unit', unit: 'second' });
  const minutes = Math.ceil(seconds / 60);
  if (minutes < 120) return formatNumber(minutes, { style: 'unit', unit: 'minute' });
  return formatNumber(seconds / 3600, { style: 'unit', unit: 'hour', maximumFractionDigits: 1 });
}

/** A wait's seconds as a clock: 2:05, 1:02:05. */
export function clock(seconds: number): string {
  const s = Math.max(0, Math.floor(seconds));
  const pad = (part: number) => String(part).padStart(2, '0');
  const hours = Math.floor(s / 3600);
  const minutes = Math.floor(s / 60) % 60;
  return hours ? `${hours}:${pad(minutes)}:${pad(s % 60)}` : `${minutes}:${pad(s % 60)}`;
}

/**
 * What the step's row says of its measure, after the step's message: "18.2 of 43 MB · 21 kB/s ·
 * about 20 min left" for a transfer; none for a wait, whose clock is the row's value.
 */
export function measureDetail(measure: Measure, now: number): string {
  if (measure.kind === 'wait') return '';
  const parts = [amount(measure)];
  const stalled = stalledFor(measure, now);
  const speed = rate(measure);
  if (stalled !== null) {
    parts.push(ti('progress.stalled', { time: duration(stalled / 1000) }));
  } else if (speed !== null) {
    parts.push(inUnit(speed, unitFor(speed), true));
    const left = secondsLeft(measure, now);
    if (left !== null && left > 0) {
      parts.push(
        left < 60 ? ti('progress.left_soon') : ti('progress.left', { time: duration(left) }),
      );
    }
  }
  return parts.join(' · ');
}

/** The row's value: the percentage of a transfer, the clock of a wait; null when it has none. */
export function measureValue(measure: Measure): string | null {
  if (measure.kind === 'wait') {
    return measure.limit === null
      ? clock(measure.elapsed)
      : ti('progress.waited', { elapsed: clock(measure.elapsed), limit: clock(measure.limit) });
  }
  const percent = percentOf(measure);
  return percent === null ? null : ti('status.percent', { percent });
}
