import { describe, expect, it, vi } from 'vitest';
import type { ActivitiesHttp } from '../../../lib/services/activities';
import type { Activity } from '../../../lib/services/types';
import { newDraft } from '../draft';
import { saveDraft } from './persist';

const activity = (id: string, name: string): Activity => ({
  id,
  name,
  icon: 'tv.png',
  order: Number(id),
  deviceIds: [],
  startSequence: [],
  stopSequence: [],
});

/** A Hub whose list is `before` until the save, then `after`. */
function hub(before: Activity[], after: Activity[]) {
  let saved = false;
  return {
    get: vi.fn(async () => ({ activities: saved ? after : before })),
    post: vi.fn(async () => {
      saved = true;
      return { ok: true };
    }),
  } as unknown as ActivitiesHttp;
}

describe('saveDraft', () => {
  const existing = [activity('1', 'Watch TV')];

  it('finds a new activity, which the Hub answers without its id, in the list read back', async () => {
    const draft = { ...newDraft(existing), name: 'Music' };

    const stored = await saveDraft(hub(existing, [...existing, activity('2', 'Music')]), draft);

    expect(stored.id).toBe('2');
  });

  it('takes the one with the name sent when another client created one meanwhile', async () => {
    const draft = { ...newDraft(existing), name: 'Music' };
    const after = [...existing, activity('2', 'Games'), activity('3', 'Music')];

    expect((await saveDraft(hub(existing, after), draft)).id).toBe('3');
  });

  it('says the Hub did not store it when no new activity can be told apart', async () => {
    const draft = { ...newDraft(existing), name: 'Music' };
    const after = [...existing, activity('2', 'Games'), activity('3', 'Films')];

    await expect(saveDraft(hub(existing, after), draft)).rejects.toThrow();
  });
});
