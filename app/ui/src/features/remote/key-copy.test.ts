import { describe, expect, it } from 'vitest';
import type { Device, RemoteSlotMap, RfSlot } from '../../lib/services/types';
import {
  movieActivity,
  receiver,
  remoteDevicesFixture,
  streamer,
  tv,
} from '../../test/fixtures/remote';
import { copyToRemote, copyToWeb } from './key-copy';
import type { KeyRole } from './keys';
import { activityKeys, MAPPED_KEYS, type PairedRemote } from './mapped-keys';
import { cellAt, placeOf } from './web-edit';
import type { WebKey, WebLayout } from './web-layout';

/** Copying keys between the web remote and a physical one (docs/BUTTON_EDITING_DESIGN.md 4.5). */
const ID = movieActivity.id;
const elite: RfSlot = { slot: 1, active: true, model: 'elite', has_screen: true };
const companion: RfSlot = { slot: 2, active: true, model: 'companion', has_screen: false };
/** Two commands of one name, told apart by transport. */
const combined: Device = {
  id: '50',
  name: 'Combined',
  type: 'Combined',
  commands: [
    { id: 'c_1', name: 'Play', transport: 'plugin', plugin: 'kodi' },
    { id: 'c_2', name: 'Play', transport: 'ir' },
  ],
};
const dimmer: Device = {
  id: '60',
  name: 'Lights',
  type: 'HomeAssistant',
  commands: [{ name: 'Brightness' }],
};
const devices = [...remoteDevicesFixture, combined, dimmer];

const bind = (device: Device, command: string, more = {}) => ({
  type: 'command',
  action: 'device_cmd',
  deviceId: device.id,
  command,
  ...more,
});
const own = (device: Device, command: string, more = {}): WebKey => ({
  deviceId: device.id,
  command,
  ...more,
});
const paired = (
  activities: RemoteSlotMap['activities'],
  slot = elite,
  more: Partial<RemoteSlotMap> = {},
): PairedRemote => ({ slot, map: { activities, ...more } });

/** A web remote with the block, Back below the arrows, Exit in a section and a button of the user's. */
const layoutOf = (
  keys: WebLayout['block']['keys'] = {},
  sections: (WebKey | null)[] = [{ key: 'play' }, null, { key: 'exit' }, own(tv, 'Guide')],
  block: Partial<WebLayout['block']> = {},
): WebLayout => ({
  block: { keys, below: [null, { key: 'back' }, own(tv, 'Source', { label: 'TV' })], ...block },
  sections: [{ title: 'Mine', keys: sections }],
});
const keysWith = (...remotes: PairedRemote[]) =>
  activityKeys(
    movieActivity,
    devices,
    remotes.map(({ map }) => map),
  );
const cellOf = (layout: WebLayout, role: KeyRole) => {
  const place = placeOf(layout, role);
  return place && cellAt(layout, place);
};

it('names the very command of a plugin, in both directions', () => {
  const plugins: Device = {
    ...combined,
    commands: ['kodi', 'cec'].map((plugin, i) => ({
      id: `p_${i}`,
      name: 'Play',
      transport: 'plugin',
      plugin,
    })),
  };
  const cec = { transport: 'plugin', plugin: 'cec' };
  const keys = activityKeys(movieActivity, [plugins], []);
  const remote = paired({ [ID]: { Play: bind(plugins, 'Play', cec) } });
  const toWeb = copyToWeb(layoutOf(), keys, remote, ID);
  expect(cellOf(toWeb.result, 'play')).toMatchObject({ commandId: 'p_1', plugin: 'cec' });

  const layout = layoutOf({}, [{ key: 'play', ...own(plugins, 'Play', cec) }]);
  const toRemote = copyToRemote(paired({}), ID, layout, keys);
  expect(toRemote.result.activities[ID]).toMatchObject({
    Play: { commandId: 'p_1', plugin: 'cec' },
  });
});

describe('from a physical remote to the web remote', () => {
  const toWeb = (layout: WebLayout, remote: PairedRemote, ...others: PairedRemote[]) =>
    copyToWeb(layout, keysWith(...others), remote, ID);

  it('copies the commands to the keys where they are, and touches nothing else', () => {
    const layout = layoutOf();
    const before = structuredClone(layout);
    const copy = toWeb(
      layout,
      paired({
        [ID]: {
          VolumeMute: bind(tv, 'Red'),
          Back: bind(tv, 'Green'),
          Exit: bind(tv, 'Blue'),
          Play: bind(tv, 'Yellow'),
          // Not of the 21 keys.
          Dvr: bind(tv, 'Guide'),
          Red: bind(tv, 'Info'),
          screen_buttons: [bind(tv, 'Info')],
          favorites: [bind(tv, 'Info')],
        },
      }),
    );

    expect(copy.changed).toEqual(['mute', 'back', 'exit', 'play']);
    expect(copy.result).toEqual({
      block: {
        keys: { mute: own(tv, 'Red') },
        below: [null, { key: 'back', ...own(tv, 'Green') }, before.block.below[2]],
      },
      sections: [
        {
          title: 'Mine',
          keys: [
            { key: 'play', ...own(tv, 'Yellow') },
            null,
            { key: 'exit', ...own(tv, 'Blue') },
            own(tv, 'Guide'),
          ],
        },
      ],
    });
    expect(layout).toEqual(before);
  });

  it('takes what the remote sends in the activity, from its Off entry too', () => {
    const copy = toWeb(layoutOf(), paired({ '-1': { VolumeMute: bind(tv, 'Red') }, [ID]: {} }));
    expect(cellOf(copy.result, 'mute')).toMatchObject(own(tv, 'Red'));
  });

  it('skips the keys the source gives no device command, or one that is gone', () => {
    const copy = toWeb(
      layoutOf(),
      paired({
        [ID]: {
          VolumeUp: { type: 'activity_stop', action: 'activity_stop' },
          VolumeDown: { type: 'layer_toggle', action: 'layer_toggle', layer: 'kodi' },
          VolumeMute: bind(tv, 'NoLonger'),
          Back: bind({ ...tv, id: '99' }, 'Back'),
          Exit: { longPress: bind(tv, 'Exit') },
          Play: { type: 'none', action: 'none' },
        },
      }),
    );
    expect(copy.changed).toEqual([]);
    expect(copy.result).toEqual(layoutOf());
    expect(copy.skipped.source).toHaveLength(Object.keys(MAPPED_KEYS).length);
  });

  it('skips a key that drives the screen of a touch remote, which is never sent', () => {
    const entry = { VolumeMute: bind(tv, 'Red'), navKeys: { back: 'VolumeMute' } };
    expect(toWeb(layoutOf(), paired({ [ID]: entry })).skipped.source).toContain('mute');
    expect(toWeb(layoutOf(), paired({ [ID]: entry }, companion)).changed).toEqual(['mute']);
  });

  it('skips the keys the web remote does not show: removed, or with the block hidden', () => {
    const remote = paired({
      [ID]: {
        VolumeMute: bind(tv, 'Red'),
        Back: bind(tv, 'Green'),
        Exit: bind(tv, 'Blue'),
        Menu: bind(tv, 'Info'),
      },
    });
    const hidden = layoutOf({}, [{ key: 'exit' }], { hidden: true });
    const copy = toWeb(hidden, remote);
    expect(copy.changed).toEqual(['exit']);
    expect(copy.skipped.absent).toEqual(['mute', 'back', 'menu']);
    expect(copy.result.block).toEqual(hidden.block);

    // One of the block's keys placed in the grid while the block is hidden is shown there.
    const moved = toWeb(layoutOf({}, [{ key: 'mute' }], { hidden: true }), remote);
    expect(moved.changed).toEqual(['mute']);
    expect(moved.result.sections[0]!.keys).toEqual([{ key: 'mute', ...own(tv, 'Red') }]);
  });

  it('writes nothing for a key that sends the same, by itself or as it follows the map', () => {
    const remote = paired({ [ID]: { VolumeUp: bind(tv, 'Red'), VolumeDown: bind(tv, 'Green') } });
    const layout = layoutOf({ volumeDown: own(tv, 'Green') });
    const copy = toWeb(layout, remote, remote);
    expect([copy.changed, copy.same]).toEqual([[], ['volumeUp', 'volumeDown']]);
    expect(copy.result).toBe(layout);
  });

  it('keeps the name, the colour and the hold of a key, not those of a command that is gone', () => {
    const look = { label: 'Mine', variant: 'accent', holdRepeat: true };
    const layout = layoutOf({}, [
      { key: 'play', ...own(tv, 'Guide', look) },
      { key: 'exit', ...own(tv, 'NoLonger', look) },
    ]);
    const copy = toWeb(layout, paired({ [ID]: { Play: bind(tv, 'Red'), Exit: bind(tv, 'Blue') } }));
    expect(copy.result.sections[0]!.keys).toEqual([
      { key: 'play', ...own(tv, 'Red', look) },
      { key: 'exit', ...own(tv, 'Blue') },
    ]);
  });

  it('names the command of a combined device, and takes a fixed value or drops the old one', () => {
    const remote = paired({
      [ID]: {
        Play: bind(combined, 'Play', { transport: 'ir' }),
        VolumeUp: bind(dimmer, 'Brightness', { value: 80 }),
        VolumeDown: bind(tv, 'Red'),
      },
    });
    const copy = toWeb(
      layoutOf({
        volumeUp: own(dimmer, 'Brightness', { value: 20 }),
        volumeDown: own(dimmer, 'Brightness', { value: 20 }),
      }),
      remote,
    );
    expect(cellOf(copy.result, 'play')).toEqual({
      key: 'play',
      ...own(combined, 'Play', { commandId: 'c_2', transport: 'ir' }),
    });
    expect(copy.result.block.keys).toEqual({
      volumeUp: own(dimmer, 'Brightness', { value: 80 }),
      volumeDown: own(tv, 'Red'),
    });
  });
});

describe('from the web remote to a physical remote', () => {
  /** `others`: the other paired remotes, whose maps the web remote follows first. */
  const toRemote = (layout: WebLayout, remote: PairedRemote, ...others: PairedRemote[]) =>
    copyToRemote(remote, ID, layout, keysWith(...others, remote));
  /** What the copy changed in the activity's entry. */
  const entryOf = (map: RemoteSlotMap) => map.activities[ID]!;
  const only = (keys: WebLayout['block']['keys'], sections: (WebKey | null)[] = []) =>
    layoutOf(keys, sections, { below: [null, null, null] });

  it('copies the keys wherever they are, not the user’s own buttons', () => {
    const layout = layoutOf(
      { mute: own(tv, 'Red') },
      [{ key: 'exit', ...own(tv, 'Blue') }, own(tv, 'Guide'), { key: 'red', ...own(tv, 'Info') }],
      { below: [own(tv, 'Source'), null, { key: 'back', ...own(tv, 'Green') }] },
    );
    const copy = toRemote(layout, paired({ '-1': {} }));
    expect(entryOf(copy.result)).toMatchObject({
      VolumeMute: bind(tv, 'Red'),
      Back: bind(tv, 'Green'),
      Exit: bind(tv, 'Blue'),
    });
    const written = Object.keys(entryOf(copy.result));
    expect(written.filter((key) => !Object.values(MAPPED_KEYS).includes(key))).toEqual([]);
    // Removed from the web remote: it sends nothing there.
    expect(copy.skipped.source).toEqual(expect.arrayContaining(['menu', 'info', 'play']));
  });

  it('copies what a key without a command of its own sends, but not back to the map it follows', () => {
    const first = paired({ [ID]: { VolumeUp: bind(tv, 'Red') } });
    const copy = toRemote(only({}), paired({ '-1': {} }, companion), first);
    // From the first remote's map, and the guess by name.
    expect(entryOf(copy.result)).toMatchObject({
      VolumeUp: bind(tv, 'Red'),
      VolumeMute: bind(receiver, 'Mute'),
      DirectionUp: bind(streamer, 'DirectionUp'),
    });

    const back = toRemote(only({}), first);
    expect(back.same).toContain('volumeUp');
    expect(entryOf(back.result)['VolumeUp']).toBe(entryOf(first.map)['VolumeUp']);
  });

  it('writes nothing for a key that sends the same from the Off entry', () => {
    const remote = paired({ '-1': { VolumeMute: bind(tv, 'Red') } });
    const copy = toRemote(only({ mute: own(tv, 'Red') }), remote);
    expect(copy.same).toContain('mute');
    expect(entryOf(copy.result)).not.toHaveProperty('VolumeMute');
    expect(copy.result.activities['-1']).toEqual(remote.map.activities['-1']);
  });

  it('leaves alone a key bound to anything else, here or for every activity, and the navigation keys', () => {
    const entry = {
      VolumeUp: { type: 'layer_toggle', action: 'layer_toggle', layer: 'kodi' },
      VolumeDown: { type: 'none', action: 'none' },
      VolumeMute: bind(tv, 'Guide'),
      navKeys: { up: 'DirectionUp' },
    };
    const remote = paired({
      '-1': { Select: { type: 'activity_stop', action: 'activity_stop' } },
      [ID]: entry,
    });
    const copy = toRemote(only({ mute: own(tv, 'Red') }), remote);
    expect(copy.skipped.kept).toEqual(['volumeUp', 'volumeDown', 'up', 'select']);
    expect(entryOf(copy.result)).toMatchObject({ ...entry, VolumeMute: bind(tv, 'Red') });
    expect(entryOf(copy.result)).not.toHaveProperty('Select');
    expect(entryOf(copy.result)).not.toHaveProperty('DirectionUp');
    // Only a touch remote has navigation keys.
    const screenless = toRemote(only({}), { ...remote, slot: companion });
    expect(screenless.changed).toContain('up');
  });

  it('keeps the long and double press, also those of the entry the key took its press from', () => {
    const holds = { longPress: bind(tv, 'Guide'), longPressMs: 700, doublePress: bind(tv, 'Info') };
    const layout = only({ mute: own(tv, 'Red'), volumeUp: own(tv, 'Blue') });
    const copy = toRemote(
      layout,
      paired({
        '-1': { VolumeUp: bind(receiver, 'VolumeUp', holds) },
        [ID]: { VolumeMute: holds },
      }),
    );
    expect(entryOf(copy.result)).toMatchObject({
      VolumeMute: bind(tv, 'Red', holds),
      VolumeUp: bind(tv, 'Blue', holds),
    });

    // The map's only activity is every other's fallback: its long press worked here too.
    const lone = toRemote(layout, paired({ '7': { VolumeMute: bind(tv, 'Info', holds) } }));
    expect(entryOf(lone.result)['VolumeMute']).toEqual(bind(tv, 'Red', holds));
  });

  it('leaves the other activities, the pages, the layers and the screen’s lists as they are', () => {
    const lists = { screen_buttons: [bind(tv, 'Info')], favorites: [bind(tv, 'Guide')] };
    const more = {
      devices: { [tv.id]: { VolumeMute: bind(tv, 'Guide') } },
      layers: { kodi: { VolumeMute: bind(tv, 'Guide') } },
    };
    const swipe = { SwipeUp: bind(tv, 'Guide') };
    const remote = paired(
      { '-1': {}, '7': { VolumeMute: bind(tv, 'Info') }, [ID]: { ...lists, ...swipe } },
      elite,
      more,
    );
    const { result } = toRemote(only({ mute: own(tv, 'Red') }), remote);
    expect(result).toMatchObject(more);
    expect(result.activities['7']).toEqual(remote.map.activities['7']);
    expect(result.activities['-1']).toEqual({});
    expect(entryOf(result)).toMatchObject({ ...lists, ...swipe, VolumeMute: bind(tv, 'Red') });
  });

  it('names the command of a combined device and its fixed value, and replaces a gone one', () => {
    const copy = toRemote(
      only({ mute: own(dimmer, 'Brightness', { value: 0 }) }, [
        { key: 'play', ...own(combined, 'Play', { commandId: 'c_1' }) },
      ]),
      paired({ [ID]: { VolumeMute: bind({ ...tv, id: '99' }, 'Mute') } }),
    );
    expect(entryOf(copy.result)).toMatchObject({
      VolumeMute: bind(dimmer, 'Brightness', { value: 0 }),
      Play: bind(combined, 'Play', { commandId: 'c_1', transport: 'plugin', plugin: 'kodi' }),
    });
  });

  it('changes nothing the second time', () => {
    const layout = layoutOf({ mute: own(tv, 'Red') });
    const first = toRemote(layout, paired({ '-1': {} }));
    const again = toRemote(layout, { slot: elite, map: first.result });
    expect(again.changed).toEqual([]);
    expect(again.result).toBe(first.result);
  });
});
