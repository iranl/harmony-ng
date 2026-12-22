import { describe, expect, it } from 'vitest';
import type { Activity } from '../../lib/services/types';
import { moveItem } from '../../lib/util/list';
import { deviceNames, inOrder, reorder } from './list';

const activity = (id: string, order: number): Activity => ({
  id,
  name: `Activity ${id}`,
  order,
  deviceIds: [],
  startSequence: [],
  stopSequence: [],
});

const orders = (changes: ReturnType<typeof reorder>) =>
  changes.map(({ activity, order }) => [activity.id, order]);

/** The orders to save when the activity at `index` moves by `delta` places. */
const moved = (list: Activity[], index: number, delta: number) =>
  orders(reorder(list, moveItem(list, index, index + delta)));

describe('deviceNames', () => {
  it('names the devices in power-on order and leaves out the deleted ones', () => {
    const devices = [
      { id: '1', name: 'Receiver', type: 'IR', commands: [] },
      { id: '3', name: 'TV', type: 'IR', commands: [] },
    ];

    expect(deviceNames({ ...activity('1', 0), deviceIds: ['3', '8', '1'] }, devices)).toEqual([
      'TV',
      'Receiver',
    ]);
  });
});

describe('inOrder', () => {
  it('puts the activities it has no place for last', () => {
    const list = [activity('a', 1), activity('new', 2), activity('b', 3)];

    expect(inOrder(list, ['b', 'gone', 'a']).map(({ id }) => id)).toEqual(['b', 'a', 'new']);
  });
});

describe('reorder', () => {
  const list = [activity('a', 1), activity('b', 2), activity('c', 5)];

  it('swaps the orders of two neighbours', () => {
    expect(moved(list, 1, -1)).toEqual([
      ['b', 1],
      ['a', 2],
    ]);
    expect(moved(list, 1, 1)).toEqual([
      ['c', 2],
      ['b', 5],
    ]);
  });

  it('spreads equal orders, which keep their stored place on the Hub', () => {
    const tied = [activity('a', 0), activity('b', 0), activity('c', 0)];

    expect(moved(tied, 2, -1)).toEqual([
      ['c', 1],
      ['b', 2],
    ]);
  });

  it('numbers the places from 0 when the orders would pass 99', () => {
    const full = [activity('a', 99), activity('b', 99)];

    expect(moved(full, 0, 1)).toEqual([
      ['b', 0],
      ['a', 1],
    ]);
  });

  it('saves a move of several places at once', () => {
    expect(moved(list, 0, 2)).toEqual([
      ['b', 1],
      ['c', 2],
      ['a', 5],
    ]);
  });

  it('does nothing past either end', () => {
    expect(moved(list, 0, -1)).toEqual([]);
    expect(moved(list, 2, 1)).toEqual([]);
  });
});
