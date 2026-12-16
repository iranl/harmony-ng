import type { Activity, Device } from '../../lib/services/types';
import { MAX_ORDER } from './draft';
import { moveItem } from '../../lib/util/list';

/** The names of the activity's devices, in power-on order; unknown ids are left out. */
export function deviceNames(activity: Activity, devices: readonly Device[]): string[] {
  return (activity.deviceIds ?? []).flatMap((id) =>
    devices.filter((device) => device.id === id).map((device) => device.name),
  );
}

/**
 * The orders to save when the activity at `index` moves one place up (-1) or down (+1) in the
 * list the Hub sorted by order. Each place keeps its order and the activities move between the
 * places; equal orders (which keep the stored place on the Hub) are spread first. Only the
 * activities whose order changes are returned.
 */
export function reorder(
  activities: readonly Activity[],
  index: number,
  delta: -1 | 1,
): Array<{ activity: Activity; order: number }> {
  const target = index + delta;
  if (target < 0 || target >= activities.length) return [];
  const orders = activities.map((activity) => activity.order);
  for (let i = 1; i < orders.length; i++) orders[i] = Math.max(orders[i], orders[i - 1] + 1);
  // Past 99 there is no room left after the last order: number the places from 0.
  const fits = orders[orders.length - 1] <= MAX_ORDER;
  return moveItem(activities, index, target)
    .map((activity, i) => ({ activity, order: fits ? orders[i] : i }))
    .filter(({ activity, order }) => activity.order !== order);
}
