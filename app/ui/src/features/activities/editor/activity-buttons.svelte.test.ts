import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { HubHttpClient } from '../../../lib/services/http';
import type { RemoteSlotMap, RfSlot } from '../../../lib/services/types';
import { movieActivity, receiver, remoteDevicesFixture, tv } from '../../../test/fixtures/remote';
import { draftFromActivity, type ActivityDraft } from '../draft';
import { ActivityButtons } from './activity-buttons.svelte';
import { keepRoles } from './control-roles';

const elite: RfSlot = { slot: 1, active: true, model_name: 'Harmony Elite' };
const companion: RfSlot = { slot: 2, active: true, model_name: 'Harmony Companion' };
const devices = remoteDevicesFixture;
const newDraft = (): ActivityDraft => ({ ...draftFromActivity(movieActivity), id: undefined });

function setup(maps: Record<number, RemoteSlotMap> = {}) {
  const saved: Array<{ path: string; body: unknown }> = [];
  const http = {
    get: vi.fn(async (path: string) => {
      const slot = Number(path.split('slot=')[1]);
      return structuredClone(maps[slot] ?? { activities: {} });
    }),
    post: vi.fn(async (path: string, body: unknown) => {
      saved.push({ path, body });
      return { ok: true };
    }),
  };
  return { http, saved, buttons: new ActivityButtons(http as unknown as HubHttpClient) };
}

describe('ActivityButtons', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('proposes roles once per set of devices, and only for a new activity', () => {
    const { buttons } = setup();

    buttons.proposeOnce(draftFromActivity(movieActivity), devices);
    expect(buttons.choice).toEqual(keepRoles());

    buttons.proposeOnce(newDraft(), devices);
    expect(buttons.choice.volume).toBe(receiver.id);
    buttons.choice.volume = '';
    // The same devices again: the user's change stays.
    buttons.proposeOnce(newDraft(), devices);
    expect(buttons.choice.volume).toBe('');
  });

  it('undoes back to the choice from before the first proposal', () => {
    const { buttons } = setup();
    buttons.choice.channels = tv.id;
    buttons.proposeOnce(newDraft(), devices);
    buttons.proposeOnce({ ...newDraft(), deviceIds: [receiver.id] }, devices);

    buttons.undo();
    expect(buttons.choice).toEqual({ ...keepRoles(), channels: tv.id });
    expect(buttons.beforeProposal).toBeNull();
  });

  it('keeps the maps of the latest read only, and none after a reset', async () => {
    const { http, buttons } = setup();
    let answer: (map: RemoteSlotMap) => void = () => undefined;
    http.get.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));

    const first = buttons.load([elite]);
    await buttons.load([companion]);
    answer({ activities: {} });
    await first;
    expect(buttons.maps?.map(({ slot }) => slot.slot)).toEqual([2]);

    http.get.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
    const late = buttons.load([elite]);
    buttons.reset();
    answer({ activities: {} });
    await late;
    expect(buttons.maps).toBeNull();
  });

  it('writes nothing when no role is picked, and nothing to a map that would not change', async () => {
    const bound = {
      VolumeUp: {
        type: 'command',
        action: 'device_cmd',
        deviceId: receiver.id,
        command: 'VolumeUp',
      },
      VolumeDown: {
        type: 'command',
        action: 'device_cmd',
        deviceId: receiver.id,
        command: 'VolumeDown',
      },
      VolumeMute: { type: 'command', action: 'device_cmd', deviceId: receiver.id, command: 'Mute' },
    };
    const { saved, buttons } = setup({
      1: { activities: { '7': bound }, devices: {}, layers: {} },
    });
    await buttons.load([elite, companion]);

    await buttons.apply('7', newDraft(), devices);
    expect(saved).toEqual([]);

    buttons.choice.volume = receiver.id;
    await buttons.apply('7', newDraft(), devices);
    expect(saved).toEqual([
      {
        path: '/api/rf-mapping-save?slot=2',
        body: { activities: { '7': bound }, devices: {}, layers: {} },
      },
    ]);
    expect(buttons.savedMessage('Movie')).toBe('Movie saved');
    // Written: nothing is left to save.
    expect(buttons.changed).toBe(false);
  });

  it('writes no device the draft no longer has', async () => {
    const { saved, buttons } = setup();
    await buttons.load([elite]);
    buttons.choice.channels = tv.id;

    await buttons.apply('7', { ...newDraft(), deviceIds: [receiver.id] }, devices);
    expect(saved).toEqual([]);
  });

  it('names each remote it could not write, and the first reason', async () => {
    const { http, buttons } = setup();
    await buttons.load([elite, companion]);
    buttons.choice.volume = receiver.id;
    http.post.mockRejectedValue(new Error('Mapping too large'));

    await buttons.apply('7', newDraft(), devices);
    expect(buttons.savedMessage('Movie')).toBe(
      'Movie saved, but not the keys of Slot 1 · Harmony Elite, Slot 2 · Harmony Companion: Mapping too large',
    );
  });

  it('reads the RF status for the step, and says why it could not', async () => {
    const { http, buttons } = setup();
    http.get.mockResolvedValueOnce({ slots: [elite] } as unknown as RemoteSlotMap);
    await buttons.readStatus();
    expect(buttons.status).toEqual({ slots: [elite] });

    buttons.reset();
    expect(buttons.status).toBeNull();
    http.get.mockRejectedValueOnce(new Error('Cannot reach the Hub'));
    await buttons.readStatus();
    expect(buttons.statusError).toBe('Cannot reach the Hub');
  });
});
