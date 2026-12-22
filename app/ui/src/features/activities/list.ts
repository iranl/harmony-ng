import type { Activity, Device } from '../../lib/services/types';
import { MAX_ORDER } from './draft';

/** The names of the activity's devices, in power-on order; unknown ids are left out. */
export function deviceNames(activity: Activity, devices: readonly Device[]): string[] {
  return (activity.deviceIds ?? []).flatMap((id) =>
    devices.filter((device) => device.id === id).map((device) => device.name),
  );
}

/** The activities in the order of `ids`; the ones it does not name follow, in their own order. */
export function inOrder(activities: readonly Activity[], ids: readonly string[]): Activity[] {
  const place = ({ id }: Activity): number => (ids.includes(id) ? ids.indexOf(id) : ids.length);
  return [...activities].sort((a, b) => place(a) - place(b));
}

/**
 * The orders to save to turn `stored`, the list the Hub sorted by order, into `wanted`, the same
 * activities in another order. Each place keeps its order and the activities move between the
 * places; equal orders (which keep the stored place on the Hub) are spread first. Only the
 * activities whose order changes are returned.
 */
export function reorder(
  stored: readonly Activity[],
  wanted: readonly Activity[],
): Array<{ activity: Activity; order: number }> {
  const orders = stored.map((activity) => activity.order);
  for (let i = 1; i < orders.length; i++) orders[i] = Math.max(orders[i], orders[i - 1] + 1);
  // Past 99 there is no room left after the last order: number the places from 0.
  const fits = orders.length === 0 || orders[orders.length - 1] <= MAX_ORDER;
  return wanted
    .map((activity, i) => ({ activity, order: fits ? orders[i] : i }))
    .filter(({ activity, order }) => activity.order !== order);
}
