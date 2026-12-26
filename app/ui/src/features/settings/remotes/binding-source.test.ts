import { describe, expect, it } from 'vitest';
import type { Device, RemoteSlotMap } from '../../../lib/services/types';
import {
  fallbackId,
  hasOwnPress,
  holdsOnly,
  inheritedBinding,
  isBound,
  noneAction,
  resolveBinding,
  sameNameCommand,
  startPageOf,
  withActivityKey,
  withBinding,
  withStartPage,
} from './binding-source';
import { NOTHING, type MapContext } from './button-map';

const devices = [
  { id: '1', name: 'TV', commands: ['Back', 'VolumeUp', '5', 'Enter', 'Mute'] },
  { id: '2', name: 'Amp', commands: [{ id: '9', name: 'volumeup' }] },
] as Device[];
const tv = { action: 'device_cmd', deviceId: '1', command: 'Back' };
const amp = { action: 'device_cmd', deviceId: '2', command: 'volumeup' };
const map = (activities: RemoteSlotMap['activities'], rest: Partial<RemoteSlotMap> = {}) =>
  ({ activities, devices: {}, layers: {}, ...rest }) as RemoteSlotMap;
const inActivity = (activityId: string): MapContext => ({
  scope: 'activity',
  activityId,
  deviceId: '',
  layer: '',
});

describe('binding-source', () => {
  it("finds the fallback entry as hub_rf does: -1, default, then the map's only activity", () => {
    expect(fallbackId({ '-1': {}, default: { Back: tv } })).toBe('-1');
    expect(fallbackId({ default: {}, '10': { Back: tv } })).toBe('default');
    expect(fallbackId({ '10': { Back: tv }, '11': {} })).toBe('10');
    expect(fallbackId({ '10': { Back: tv }, '11': { Back: tv } })).toBeNull();
  });

  it("resolves an activity's key: its own, else the fallback's, and a null ends the search", () => {
    const keys = map({
      '-1': { Back: tv, VolumeUp: amp, Menu: tv },
      '10': { Back: amp, Menu: null },
    });
    expect(resolveBinding(keys, inActivity('10'), 'Back', devices)).toEqual({
      source: 'here',
      binding: amp,
    });
    expect(resolveBinding(keys, inActivity('10'), 'VolumeUp', devices)).toEqual({
      source: 'default',
      binding: amp,
    });
    expect(resolveBinding(keys, inActivity('10'), 'Menu', devices).source).toBe('none');
    // The Off context shows the fallback entry as its own.
    expect(resolveBinding(keys, inActivity('-1'), 'Back', devices).source).toBe('here');
  });

  it('ends the activity on Off, with the long press the map gives a remote that sends Off', () => {
    const long = { longPress: amp };
    const keys = map({ '-1': { PowerOffActivity: long }, '10': {} });
    // A touch remote ends the activity itself and never sends the key.
    expect(resolveBinding(keys, inActivity('10'), 'PowerOffActivity', devices)).toEqual({
      source: 'fixed',
      binding: null,
    });
    const offIsKey = { offIsKey: true };
    expect(resolveBinding(keys, inActivity('10'), 'PowerOffActivity', devices, offIsKey)).toEqual({
      source: 'fixed',
      binding: long,
    });
    // A press of its own runs instead; a binding with no press at all makes Off do nothing.
    const pressed = { ...amp, longPress: tv };
    const own = map({ '-1': { PowerOffActivity: long }, '10': { PowerOffActivity: pressed } });
    expect(resolveBinding(own, inActivity('10'), 'PowerOffActivity', devices, offIsKey)).toEqual({
      source: 'here',
      binding: pressed,
    });
    const double = map({ '-1': { PowerOffActivity: { doublePress: amp } } });
    expect(
      resolveBinding(double, inActivity('10'), 'PowerOffActivity', devices, offIsKey).source,
    ).toBe('fixed');
    // A null of the activity's own ends the search: the fallback's press is not read.
    const ownNull = map({ '-1': { PowerOffActivity: amp }, '10': { PowerOffActivity: null } });
    expect(
      resolveBinding(ownNull, inActivity('10'), 'PowerOffActivity', devices, offIsKey),
    ).toEqual({ source: 'here', binding: null });
    // The Off context shows the fallback entry's Off as its own.
    expect(
      resolveBinding(ownNull, inActivity('-1'), 'PowerOffActivity', devices, offIsKey).source,
    ).toBe('here');
    for (const nothing of [{}, null, { action: 'none' }]) {
      const keys = map({ '-1': { PowerOffActivity: nothing } });
      const found = resolveBinding(keys, inActivity('10'), 'PowerOffActivity', devices, offIsKey);
      expect(found.source).toBe('default');
      expect(isBound(found.binding)).toBe(false);
    }
  });

  it("reads a layer's Off only on a remote that sends it", () => {
    const keys = map({}, { layers: { amp: { PowerOffActivity: { longPress: amp } } } });
    const inLayer: MapContext = { ...inActivity('10'), scope: 'layer', layer: 'amp' };
    expect(resolveBinding(keys, inLayer, 'PowerOffActivity', devices)).toEqual({
      source: 'fixed',
      binding: null,
    });
    expect(resolveBinding(keys, inLayer, 'PowerOffActivity', devices, { offIsKey: true })).toEqual({
      source: 'here',
      binding: { longPress: amp },
    });
    // A hand-made map: the types have no null in a layer.
    const nulled = map({}, { layers: JSON.parse('{"amp":{"Back":null}}') });
    expect(resolveBinding(nulled, inLayer, 'Back', devices)).toEqual({
      source: 'here',
      binding: null,
    });
    expect(holdsOnly({ longPress: amp })).toBe(true);
    expect(holdsOnly({ doublePress: amp })).toBe(true);
    expect(holdsOnly({ ...tv, longPress: amp })).toBe(false);
    expect(holdsOnly({})).toBe(false);
  });

  it("shows the only activity's keys in Off as inherited", () => {
    const keys = map({ '10': { Back: tv } });
    expect(resolveBinding(keys, inActivity('-1'), 'Back', devices)).toEqual({
      source: 'default',
      binding: tv,
    });
  });

  it("resolves a device page's key: its own, else the device's command of the same name", () => {
    const keys = map({}, { devices: { '1': { Back: amp } } });
    const onTv: MapContext = { ...inActivity(''), scope: 'device', deviceId: '1' };
    expect(resolveBinding(keys, onTv, 'Back', devices).source).toBe('here');
    expect(resolveBinding(keys, onTv, 'VolumeUp', devices)).toEqual({
      source: 'name',
      binding: { action: 'device_cmd', deviceId: '1', command: 'VolumeUp' },
    });
    expect(resolveBinding(keys, onTv, 'Guide', devices).source).toBe('none');
  });

  it("gives a home control key a device's page leaves alone what it does in the activity", () => {
    const lamp = { action: 'device_cmd', deviceId: '2', command: 'volumeup' };
    const onTv = (activityId: string): MapContext => ({
      ...inActivity(activityId),
      scope: 'device',
      deviceId: '1',
    });
    const at = (page: unknown, key: string, own: unknown = lamp, activityId = '10') =>
      resolveBinding(
        map(
          { '-1': { Ha2: tv, RockerUp: tv }, '10': { [key]: own } },
          { devices: { '1': page } as RemoteSlotMap['devices'] },
        ),
        onTv(activityId),
        key,
        devices,
      );
    for (const key of ['Ha1', 'Ha2', 'Ha3', 'Ha4', 'RockerUp', 'RockerDown']) {
      expect(at({}, key)).toEqual({ source: 'default', binding: lamp });
    }
    // The activity's entry, then the fallback's, as outside the page.
    const keys = map({ '-1': { Ha2: tv }, '10': { Ha1: lamp } });
    expect(resolveBinding(keys, onTv('10'), 'Ha2', devices)).toEqual({
      source: 'default',
      binding: tv,
    });
    expect(resolveBinding(keys, onTv('-1'), 'Ha2', devices).source).toBe('default');
    expect(resolveBinding(keys, onTv('-1'), 'Ha1', devices).source).toBe('none');
    // Any entry of the page comes first: a long press alone, an empty one, a null.
    expect(at({ Ha1: { longPress: tv } }, 'Ha1')).toEqual({
      source: 'here',
      binding: { longPress: tv },
    });
    for (const quiet of [{}, NOTHING]) {
      expect(at({ Ha1: quiet }, 'Ha1')).toEqual({ source: 'here', binding: quiet });
    }
    expect(at({ Ha1: null }, 'Ha1')).toEqual({ source: 'none', binding: null });
    // Then the device's command of the key's name.
    const named = [{ id: '1', name: 'TV', commands: ['ha1'] }] as Device[];
    expect(resolveBinding(keys, onTv('10'), 'Ha1', named).source).toBe('name');
    // The remote asks for no confirm there, so the Hub sends nothing.
    expect(at({}, 'Ha1', { ...lamp, confirm: true })).toEqual({ source: 'none', binding: null });
    // Every other key stays the page's.
    expect(at({}, 'Guide').source).toBe('none');
  });

  it("stores nothing with None on a home control key of a device's page", () => {
    const onTv: MapContext = { ...inActivity('10'), scope: 'device', deviceId: '1' };
    const none = (keys: RemoteSlotMap, key: string, onPage = true) =>
      noneAction(
        key,
        resolveBinding(keys, onTv, key, devices),
        inheritedBinding(keys, onTv, key, devices),
        { offIsKey: false, inLayer: false, onPage },
      );
    const keys = map(
      { '10': { Ha1: tv, Ha2: { longPress: tv } } },
      { devices: { '1': { Ha1: amp } } },
    );
    // What the page's own binding hides, and gives back when it is removed.
    expect(inheritedBinding(keys, onTv, 'Ha1', devices)).toEqual({
      source: 'default',
      binding: tv,
    });
    expect(none(keys, 'Ha1')).toBe('nothing');
    // Another activity can give the key a press that this one does not.
    expect(none(keys, 'Ha2')).toBe('nothing');
    expect(none(keys, 'RockerUp')).toBe('nothing');
    const quiet = withBinding(keys, onTv, 'Ha1', NOTHING);
    expect(quiet.devices).toEqual({ '1': { Ha1: NOTHING } });
    expect(isBound(resolveBinding(quiet, onTv, 'Ha1', devices).binding)).toBe(false);
    expect(inheritedBinding(keys, onTv, 'Guide', devices)).toBeNull();
    expect(none(keys, 'Guide')).toBeNull();
  });

  it("sends a device's Mute for VolumeMute and its Return for Back, as hub_rf's aliases", () => {
    const onDevice = (commands: string[]) => ({ id: '3', name: 'Box', commands }) as Device;
    expect(sameNameCommand(onDevice(['Mute', 'Return']), 'VolumeMute')).toBe('Mute');
    expect(sameNameCommand(onDevice(['MUTE', 'return']), 'Back')).toBe('return');
    // The key's own name comes first.
    expect(sameNameCommand(onDevice(['Return', 'Back']), 'Back')).toBe('Back');
    expect(sameNameCommand(onDevice(['Dash', '.']), 'NumberPlus')).toBe('.');
  });

  it('resolves a layer key: its own, even empty; else the activity applies', () => {
    const keys = map({}, { layers: { amp: { Back: {} } } });
    const inLayer: MapContext = { ...inActivity(''), scope: 'layer', layer: 'amp' };
    expect(resolveBinding(keys, inLayer, 'Back', devices)).toEqual({ source: 'here', binding: {} });
    expect(resolveBinding(keys, inLayer, 'Menu', devices).source).toBe('none');
  });

  it("sends a number key to the activity's number pad device", () => {
    const keys = map({ '-1': { Number5: amp }, '10': { numpadDevice: '1' } });
    expect(resolveBinding(keys, inActivity('10'), 'Number5', devices)).toEqual({
      source: 'name',
      binding: { action: 'device_cmd', deviceId: '1', command: '5' },
    });
    expect(sameNameCommand(devices[0]!, 'NumberEnter')).toBe('Enter');
    // A number pad device without the key ends the search: hub_rf sends nothing.
    const missing = map({ '-1': { Number7: amp }, '10': { numpadDevice: '1' } });
    expect(resolveBinding(missing, inActivity('10'), 'Number7', devices)).toEqual({
      source: 'none',
      binding: null,
    });
    // Turned off for the activity: the fallback entry's binding again.
    const off = map({ '-1': { Number5: amp }, '10': { numpadDevice: '1', numpadDisabled: true } });
    expect(resolveBinding(off, inActivity('10'), 'Number5', devices).source).toBe('default');
  });

  it("takes the fallback's number pad only for an entry that binds nothing", () => {
    const pad = { numpadDevice: '1' };
    // Navigation keys alone bind nothing: the fallback's pad still sends the digits.
    const navOnly = map({ '-1': pad, '10': { navKeys: { select: 'Select' } } });
    expect(resolveBinding(navOnly, inActivity('10'), 'Number5', devices)).toEqual({
      source: 'name',
      binding: { action: 'device_cmd', deviceId: '1', command: '5' },
    });
    // So does the order of the activity's devices, alone or with them.
    for (const more of [{}, { navKeys: { select: 'Select' } }]) {
      const ordered = map({ '-1': pad, '10': { deviceOrder: ['2', '1'], ...more } });
      expect(resolveBinding(ordered, inActivity('10'), 'Number5', devices).source).toBe('name');
    }
    // An entry that binds a key of its own has no pad unless it names one, as before.
    const own = map({ '-1': pad, '10': { VolumeUp: amp, navKeys: { select: 'Select' } } });
    expect(resolveBinding(own, inActivity('10'), 'Number5', devices).source).toBe('none');
    // An empty entry is not "only navigation keys": it ends the number pad, as hub_rf does.
    const empty = map({ '-1': pad, '10': {} });
    expect(resolveBinding(empty, inActivity('10'), 'Number5', devices).source).toBe('none');
  });

  it('keeps the fallback where it was when an edit would move it', () => {
    // The only activity is the fallback: filling a second one writes it out as -1 first.
    const only = map({ '10': { Back: tv, screen_buttons: [] } });
    expect(withActivityKey(only, '11', 'Menu', amp).activities).toEqual({
      '10': { Back: tv, screen_buttons: [] },
      '11': { Menu: amp },
      '-1': { Back: tv },
    });
    // The copy leaves out the activity's own lists and grid switches: the Hub sends each entry's.
    const favorites = map({
      '10': {
        Back: tv,
        favorites: [{ label: 'Back', deviceId: '1', command: 'Back' }],
        favoritesEnabled: true,
        favorites_enabled: true,
        favoritesIconOnly: true,
        favorites_icon_only: true,
      },
    });
    expect(withActivityKey(favorites, '11', 'Menu', amp).activities['-1']).toEqual({ Back: tv });
    // Two activities and no fallback: emptying one would make the other the fallback.
    const two = map({ '10': { Back: tv }, '11': { Menu: amp } });
    expect(withActivityKey(two, '11', 'Menu', null).activities).toEqual({
      '10': { Back: tv },
      '-1': {},
    });
    // An edit that leaves the fallback alone changes only its own entry.
    const fallback = map({ '-1': { Back: tv }, '10': { Menu: amp } });
    expect(withActivityKey(fallback, '10', 'Menu', null).activities).toEqual({
      '-1': { Back: tv },
    });
  });

  it('keeps the number pad an activity took from the fallback when it gets its first key', () => {
    const pad = { numpadDevice: '1', numpadDisabled: false };
    const five = (edited: RemoteSlotMap) =>
      resolveBinding(edited, inActivity('10'), 'Number5', devices).binding?.command;
    const before = map({ '-1': { Back: tv, ...pad } });
    const after = withActivityKey(before, '10', 'Menu', amp);
    expect(after.activities['10']).toEqual({ Menu: amp, ...pad });
    expect([five(before), five(after)]).toEqual(['5', '5']);

    // An entry of navigation keys alone took it from there too; navigation keys alone need no copy.
    const nav = withActivityKey(before, '10', 'navKeys', { up: 'DirectionUp' });
    expect(nav.activities['10']).toEqual({ navKeys: { up: 'DirectionUp' } });
    expect(five(withActivityKey(nav, '10', 'Menu', amp))).toBe('5');

    // From the only other activity, whose keys become the fallback.
    const only = withActivityKey(map({ '11': { numpadDevice: '1' } }), '10', 'Menu', amp);
    expect(five(only)).toBe('5');

    // Nothing set, nothing written.
    expect(withStartPage(before, '10', 'commands').activities).toEqual(before.activities);

    // An entry with keys had none, and a number pad set by hand is the activity's own.
    const filled = map({ '-1': pad, '10': { Back: tv } });
    expect(withActivityKey(filled, '10', 'Menu', amp).activities['10']).toEqual({
      Back: tv,
      Menu: amp,
    });
    const off = map({ '-1': { numpadDisabled: true } });
    expect(withActivityKey(off, '10', 'numpadDevice', '1').activities['10']).toEqual({
      numpadDevice: '1',
    });
  });

  it('reads and sets the page an activity opens on', () => {
    expect(startPageOf(map({ '10': { Back: tv } }), '10')).toBe('commands');
    expect(startPageOf(map({}), '10')).toBe('commands');
    expect(startPageOf(map({ '10': { startPage: 'favorites' } }), '10')).toBe('favorites');
    expect(startPageOf(map({ '10': { startPage: 'gestures' } }), '10')).toBe('commands');
    // A map saved before startPage: numpadFirst; startPage wins when both are there.
    expect(startPageOf(map({ '10': { numpadFirst: true } }), '10')).toBe('numpad');
    expect(startPageOf(map({ '10': { numpadFirst: true, startPage: 'favorites' } }), '10')).toBe(
      'favorites',
    );
    const old = map({ '-1': {}, '10': { Back: tv, numpadFirst: true } });
    expect(withStartPage(old, '10', 'favorites').activities['10']).toEqual({
      Back: tv,
      startPage: 'favorites',
    });
    expect(withStartPage(old, '10', 'commands').activities['10']).toEqual({ Back: tv });
    expect(withStartPage(map({ '-1': {} }), '10', 'numpad').activities).toEqual({
      '-1': {},
      '10': { startPage: 'numpad' },
    });
  });

  it('keeps the page an activity opens on out of the fallback made explicit', () => {
    const only = map({ '10': { Back: tv, startPage: 'numpad', numpadFirst: true } });
    expect(withActivityKey(only, '-1', 'Menu', amp).activities['-1']).toEqual({
      Back: tv,
      Menu: amp,
    });
  });

  it('edits the fallback entry from Off, whatever its name', () => {
    expect(withActivityKey(map({ default: {} }), '-1', 'Back', tv).activities).toEqual({
      default: { Back: tv },
    });
    // The only activity's keys keep applying to Off once -1 exists.
    expect(withActivityKey(map({ '10': { Menu: amp } }), '-1', 'Back', tv).activities).toEqual({
      '10': { Menu: amp },
      '-1': { Menu: amp, Back: tv },
    });
    // An emptied -1 stays: without it another entry would become the fallback.
    expect(withActivityKey(map({ '-1': { Back: tv } }), '-1', 'Back', null).activities).toEqual({
      '-1': {},
    });
  });

  it('binds on a device page or in a layer, and keeps an emptied layer', () => {
    const onTv: MapContext = { ...inActivity(''), scope: 'device', deviceId: '1' };
    const inLayer: MapContext = { ...inActivity(''), scope: 'layer', layer: 'amp' };
    const bound = withBinding(map({}), onTv, 'Back', amp);
    expect(bound.devices).toEqual({ '1': { Back: amp } });
    expect(withBinding(bound, onTv, 'Back', {}).devices).toEqual({});
    const layered = withBinding(map({}, { layers: { amp: { Back: tv } } }), inLayer, 'Back', {});
    expect(layered.layers).toEqual({ amp: {} });
  });

  const sendsOff = { offIsKey: true, inLayer: false };

  it('tells what an activity inherits without its own binding, and what None then stores', () => {
    const keys = map({ '-1': { Back: tv, Menu: { longPress: tv } }, '10': { Back: NOTHING } });
    const back = inheritedBinding(keys, inActivity('10'), 'Back', devices);
    expect(back).toEqual({ source: 'default', binding: tv });
    const current = resolveBinding(keys, inActivity('10'), 'Back', devices);
    expect(noneAction('Back', current, back, sendsOff)).toBe('nothing');
    // A long press alone is no press to override.
    const menu = inheritedBinding(keys, inActivity('10'), 'Menu', devices);
    expect(noneAction('Menu', current, menu, sendsOff)).toBeNull();
    expect(inheritedBinding(keys, inActivity('10'), 'Guide', devices)?.binding).toBeNull();
    expect(inheritedBinding(keys, inActivity('-1'), 'Back', devices)).toBeNull();
    expect(noneAction('Back', current, null, sendsOff)).toBeNull();
  });

  it("ends the activity with Off's None, and keeps an Off that does nothing doing nothing", () => {
    const offIsKey = { offIsKey: true };
    const offIn = (fallback: unknown, own: unknown = amp) => {
      const keys = map({ '-1': { PowerOffActivity: fallback }, '10': { PowerOffActivity: own } });
      const at = inActivity('10');
      const current = resolveBinding(keys, at, 'PowerOffActivity', devices, offIsKey);
      const inherited = inheritedBinding(keys, at, 'PowerOffActivity', devices, offIsKey);
      return (offIsKey = true) =>
        noneAction('PowerOffActivity', current, inherited, { offIsKey, inLayer: false });
    };
    expect(offIn(amp)()).toBe('stop');
    expect(offIn({})()).toBe('stop');
    expect(offIn(null)()).toBe('stop');
    expect(offIn({ longPress: tv })()).toBeNull();
    for (const nothing of [{}, null, { action: 'none' }]) {
      expect(offIn(amp, nothing)()).toBe('nothing');
    }
    // Inherited from the fallback entry, an Off that does nothing keeps doing nothing too.
    const fromFallback = map({ '-1': { PowerOffActivity: {} } });
    const at = inActivity('10');
    const fallbackOff = resolveBinding(fromFallback, at, 'PowerOffActivity', devices, offIsKey);
    const withoutOwn = inheritedBinding(fromFallback, at, 'PowerOffActivity', devices, offIsKey);
    expect(noneAction('PowerOffActivity', fallbackOff, withoutOwn, sendsOff)).toBe('nothing');

    // In a key layer None stores "nothing", so that a hold set with it cannot make the press end
    // the activity; a layer Off with only a hold, whose press ends the activity, gets the stop.
    const layers = {
      amp: { PowerOffActivity: {} },
      tv: { PowerOffActivity: amp },
      hold: { PowerOffActivity: { longPress: tv } },
      double: { PowerOffActivity: { doublePress: tv } },
    };
    const keys = map({}, { layers });
    const inLayer = (layer: string) => {
      const context: MapContext = { ...inActivity('10'), scope: 'layer', layer };
      const current = resolveBinding(keys, context, 'PowerOffActivity', devices, offIsKey);
      return noneAction('PowerOffActivity', current, null, { offIsKey: true, inLayer: true });
    };
    expect(inLayer('amp')).toBe('nothing');
    expect(inLayer('tv')).toBe('nothing');
    expect(inLayer('hold')).toBe('stop');
    expect(inLayer('double')).toBe('stop');
    expect(inLayer('none')).toBe('nothing');
    // On a remote that does not send Off, Off is any key.
    expect(offIn(amp)(false)).toBe('nothing');
    expect(offIn({ longPress: tv })(false)).toBeNull();
  });

  it('finds a press of its own as hub_rf does', () => {
    expect(hasOwnPress({ action: 'help' })).toBe(true);
    expect(hasOwnPress({ type: 'help' })).toBe(true);
    expect(hasOwnPress({ command: 'Mute' })).toBe(true);
    expect(hasOwnPress({ commandId: '7' })).toBe(true);
    expect(hasOwnPress({ action: '' })).toBe(false);
    expect(hasOwnPress({ longPress: tv })).toBe(false);
    expect(hasOwnPress(null)).toBe(false);
  });
});
