import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { HubHttpClient } from '../../../lib/services/http';
import type { RemoteSlotMap, RfSlot } from '../../../lib/services/types';
import {
  movieActivity,
  receiver,
  remoteDevicesFixture,
  streamer,
  tv,
} from '../../../test/fixtures/remote';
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

  it('proposes roles once per set of devices, for a new activity and a paired remote only', async () => {
    const { buttons } = setup();
    buttons.proposeOnce(newDraft(), devices);
    expect(buttons.choice).toEqual(keepRoles());
    await buttons.load([]);
    buttons.proposeOnce(newDraft(), devices);
    expect(buttons.choice).toEqual(keepRoles());

    await buttons.load([elite]);
    buttons.proposeOnce(draftFromActivity(movieActivity), devices);
    expect(buttons.choice).toEqual(keepRoles());
    buttons.proposeOnce(newDraft(), devices);
    expect(buttons.choice.volume).toBe(receiver.id);
    buttons.choice.volume = '';
    // The same devices again: the user's change stays.
    buttons.proposeOnce(newDraft(), devices);
    expect(buttons.choice.volume).toBe('');
  });

  it('keeps a role picked by hand when the devices change, on a device still there', async () => {
    const { buttons } = setup();
    await buttons.load([elite]);
    buttons.proposeOnce(newDraft(), devices);
    buttons.choice.channels = receiver.id;
    buttons.choice.navigation = tv.id;
    buttons.choice.volume = '';

    buttons.proposeOnce({ ...newDraft(), deviceIds: [receiver.id, streamer.id] }, devices);
    // Channels stays on the receiver, and Volume at "Not set"; navigation was on the TV, which
    // the activity left.
    expect(buttons.choice.channels).toBe(receiver.id);
    expect(buttons.choice.volume).toBe('');
    expect(buttons.choice.navigation).toBe(streamer.id);
  });

  it('undoes back to the choice from before the first proposal', async () => {
    const { buttons } = setup();
    await buttons.load([elite]);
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
      VolumeUp: { deviceId: receiver.id, command: 'VolumeUp' },
      VolumeDown: { command: 'VolumeDown', action: 'device_cmd', deviceId: receiver.id },
      VolumeMute: { type: 'command', action: 'device_cmd', deviceId: receiver.id, command: 'Mute' },
    };
    const { saved, buttons } = setup({ 1: { activities: { '-1': {}, '7': bound } } });
    await buttons.load([elite, companion]);

    await buttons.plan(newDraft(), devices).apply('7');
    expect(saved).toEqual([]);

    buttons.choice.volume = receiver.id;
    const keys = buttons.plan(newDraft(), devices);
    await keys.apply('7');
    expect(saved.map(({ path }) => path)).toEqual(['/api/rf-mapping-save?slot=2']);
    expect(keys.message('Movie')).toBe('Movie saved');
    // Written: nothing is left to save.
    expect(buttons.changed).toBe(false);
  });

  it('writes what was chosen when the save started, and leaves the next activity’s choice', async () => {
    const { saved, buttons } = setup();
    await buttons.load([elite]);
    buttons.choice.volume = receiver.id;
    const keys = buttons.plan(newDraft(), devices);

    // Another activity opened before the Hub answered the save, and a role picked there.
    buttons.reset();
    buttons.choice.channels = tv.id;
    await keys.apply('7');

    expect(saved).toHaveLength(1);
    const written = (saved[0]!.body as RemoteSlotMap).activities['7']!;
    expect(written).toHaveProperty('VolumeUp');
    expect(written).not.toHaveProperty('ChannelUp');
    expect(buttons.choice).toEqual({ ...keepRoles(), channels: tv.id });
  });

  it('reads and writes an older map with its activities moved into "activities"', async () => {
    const fallback = { Guide: { deviceId: tv.id, command: 'Guide' } };
    const { saved, buttons } = setup({ 1: { '-1': fallback } as unknown as RemoteSlotMap });
    await buttons.load([elite]);
    expect(buttons.maps?.[0]?.map?.activities).toEqual({ '-1': fallback });

    buttons.choice.volume = receiver.id;
    await buttons.plan(newDraft(), devices).apply('7');
    const written = saved[0]!.body as RemoteSlotMap;
    expect(written).not.toHaveProperty('-1');
    expect(written.activities['-1']).toEqual(fallback);
    expect(written.activities['7']).toHaveProperty('VolumeUp');
  });

  it('writes no device the draft no longer has', async () => {
    const { saved, buttons } = setup();
    await buttons.load([elite]);
    buttons.choice.channels = tv.id;

    await buttons.plan({ ...newDraft(), deviceIds: [receiver.id] }, devices).apply('7');
    expect(saved).toEqual([]);
  });

  it('names each remote it could not write, with its reason', async () => {
    const { http, buttons } = setup();
    await buttons.load([elite, companion]);
    buttons.choice.volume = receiver.id;
    http.post
      .mockRejectedValueOnce(new Error('Mapping too large'))
      .mockRejectedValueOnce(new Error('Remote map is corrupt'));

    const keys = buttons.plan(newDraft(), devices);
    await keys.apply('7');
    expect(keys.message('Movie')).toBe(
      'Movie saved, but not all its keys: Slot 1 · Harmony Elite: Mapping too large; Slot 2 · Harmony Companion: Remote map is corrupt',
    );
  });

  it('sums up the draft’s devices only, and says when no remote is paired', async () => {
    const { buttons } = setup();
    buttons.choice.volume = receiver.id;
    buttons.choice.channels = tv.id;
    expect(buttons.summary([receiver])).toBe('Volume: AV Receiver');

    await buttons.load([]);
    expect(buttons.summary([receiver])).toBe('No Harmony remote is paired');
  });

  it('reads the RF status for the step, drops an answer from before a reset, and says why it could not', async () => {
    const { http, buttons } = setup();
    http.get.mockResolvedValueOnce({ slots: [elite] } as unknown as RemoteSlotMap);
    await buttons.readStatus();
    expect(buttons.status).toEqual({ slots: [elite] });

    let answer: (status: RemoteSlotMap) => void = () => undefined;
    http.get.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
    buttons.reset();
    const late = buttons.readStatus();
    buttons.reset();
    answer({ slots: [companion] } as unknown as RemoteSlotMap);
    await late;
    expect(buttons.status).toBeNull();

    http.get.mockRejectedValueOnce(new Error('Cannot reach the Hub'));
    await buttons.readStatus();
    expect(buttons.statusError).toBe('Cannot reach the Hub');
  });
});
