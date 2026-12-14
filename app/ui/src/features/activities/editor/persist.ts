import { t } from '../../../lib/i18n/index.svelte';
import {
  getActivities,
  POWER_OFF_ID,
  saveActivity,
  type ActivitiesHttp,
} from '../../../lib/services/activities';
import type { Activity } from '../../../lib/services/types';
import {
  draftFromActivity,
  duplicateDraft,
  newDraft,
  saveRequest,
  type ActivityDraft,
} from '../draft';
import { readSequence } from '../sequence';

/** What the editor's address opens: an activity (`id`), a copy of one (`from`), or a new one. */
export interface EditorRoute {
  id?: string;
  from?: string;
}

/** The draft an address opens, from what the Hub has now; null when its activity is gone. */
export function openDraft(activities: Activity[], route: EditorRoute): ActivityDraft | null {
  if (route.id !== undefined) {
    const activity = activities.find((candidate) => candidate.id === route.id);
    if (activity) return draftFromActivity(activity);
    // Power Off has an entry once its steps were saved; until then it starts empty.
    if (route.id !== POWER_OFF_ID) return null;
    return { ...newDraft(activities), id: POWER_OFF_ID, name: 'PowerOff', icon: 'power.png' };
  }
  if (route.from !== undefined) {
    const source = activities.find((candidate) => candidate.id === route.from);
    return source
      ? duplicateDraft(source, activities, t('activities.copy_name', { name: source.name }))
      : null;
  }
  return newDraft(activities);
}

/**
 * Saves the draft and reads back what the Hub stored, the only source of truth
 * (docs/UI_DESIGN.md 10.2): the stored activity, or an error when the Hub did not keep it as sent.
 * The Hub answers a new activity without its id, so it is the one the list did not have before;
 * when another client created one meanwhile, the one with the name sent.
 */
export async function saveDraft(http: ActivitiesHttp, draft: ActivityDraft): Promise<Activity> {
  const before = (await getActivities(http)).activities.map((activity) => activity.id);
  const request = saveRequest(draft);
  await saveActivity(http, request);
  const after = (await getActivities(http)).activities;
  const created = after.filter((activity) => !before.includes(activity.id));
  const stored =
    draft.id !== undefined
      ? after.find((activity) => activity.id === draft.id)
      : (created.find((activity) => activity.name === request.name) ??
        (created.length === 1 ? created[0] : undefined));
  if (
    !stored ||
    readSequence(stored.startSequence).length !== draft.startSequence.length ||
    readSequence(stored.stopSequence).length !== draft.stopSequence.length
  ) {
    throw new Error(t('activity_editor.not_stored'));
  }
  return stored;
}
