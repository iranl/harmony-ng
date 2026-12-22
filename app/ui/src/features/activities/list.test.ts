import { describe, expect, it } from 'vitest';
import type { Activity } from '../../lib/services/types';
import { deviceNames, reorder } from './list';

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

describe('reorder', () => {
  const list = [activity('a', 1), activity('b', 2), activity('c', 5)];

  it('swaps the orders of two neighbours', () => {
    expect(orders(reorder(list, 1, -1))).toEqual([
      ['b', 1],
      ['a', 2],
    ]);
    expect(orders(reorder(list, 1, 1))).toEqual([
      ['c', 2],
      ['b', 5],
    ]);
  });

  it('spreads equal orders, which keep their stored place on the Hub', () => {
    const tied = [activity('a', 0), activity('b', 0), activity('c', 0)];

    expect(orders(reorder(tied, 2, -1))).toEqual([
      ['c', 1],
      ['b', 2],
    ]);
  });

  it('numbers the places from 0 when the orders would pass 99', () => {
    const full = [activity('a', 99), activity('b', 99)];

    expect(orders(reorder(full, 0, 1))).toEqual([
      ['b', 0],
      ['a', 1],
    ]);
  });

  it('does nothing past either end', () => {
    expect(reorder(list, 0, -1)).toEqual([]);
    expect(reorder(list, 2, 1)).toEqual([]);
  });
});
