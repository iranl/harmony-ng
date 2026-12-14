import type { HubHttpClient } from '../../../lib/services/http';
import type { ActivitiesResponse } from '../../../lib/services/types';

/**
 * The activity names the System page's status shows next to the running activity's id. A plain
 * read until the shared activities service of the Activities lot (lot 08) is on main: then that
 * replaces it.
 */
export async function getActivityNames(
  http: Pick<HubHttpClient, 'get'>,
): Promise<ReadonlyMap<string, string>> {
  const { activities } = await http.get<ActivitiesResponse>('/api/activities');
  return new Map(activities.map((activity) => [activity.id, activity.name]));
}
