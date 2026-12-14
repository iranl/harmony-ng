import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { RfSlot } from '../../../lib/services/types';
import {
  COMPANION,
  GESTURE_PAD,
  keyName,
  NUMBER_PAD,
  physicalNavOn,
  remoteModel,
  SMART_CONTROL,
  TOUCH_REMOTE,
} from './remote-drawings';

// Shows which message a text comes from, for the test that every key has one.
const messages = vi.hoisted(() => ({ shown: false }));
vi.mock('../../../lib/i18n/index.svelte', async (original) => {
  const i18n = await original<typeof import('../../../lib/i18n/index.svelte')>();
  const t: typeof i18n.t = (key, params) => (messages.shown ? `<${key}>` : i18n.t(key, params));
  return { ...i18n, t };
});

const slot = (fields: Partial<RfSlot>): RfSlot => ({ slot: 1, active: true, ...fields });
const ids = (keys: readonly { id: string }[]) => keys.map((key) => key.id);

describe('remote-drawings', () => {
  beforeEach(async () => {
    messages.shown = false;
    await setLocale('fr');
  });

  it('names every key of every picture in the user language', () => {
    messages.shown = true;
    const drawings = [TOUCH_REMOTE, COMPANION, SMART_CONTROL, NUMBER_PAD, GESTURE_PAD];
    for (const id of new Set(drawings.flatMap((drawing) => ids(drawing.keys)))) {
      expect(keyName(id), id).toMatch(/^<remote_keys\.\w+>$/);
    }
    messages.shown = false;
    expect(keyName('Number7')).toBe('Chiffre 7');
    expect(keyName('VolumeUp')).toBe('Volume +');
    // A key this app does not know keeps the Hub's name.
    expect(keyName('Search')).toBe('Search');
  });

  it('draws each key once, the Companion with home keys and the Smart Control with playback', () => {
    for (const drawing of [TOUCH_REMOTE, COMPANION, SMART_CONTROL]) {
      expect(new Set(ids(drawing.keys)).size).toBe(drawing.keys.length);
    }
    expect(ids(COMPANION.keys)).toEqual(expect.arrayContaining(['Ha1', 'RockerUp', 'Number0']));
    expect(ids(SMART_CONTROL.keys)).not.toContain('Ha1');
    expect(ids(SMART_CONTROL.keys)).toEqual(expect.arrayContaining(['Play', 'Number0']));
  });

  it('picks the picture from the slot the RF status reports', () => {
    expect(remoteModel(slot({ model: 'elite', has_screen: true }))).toBe('touch');
    expect(remoteModel(slot({ model: 'smart_control', has_screen: false }))).toBe('smart_control');
    expect(remoteModel(slot({ model: 'companion' }))).toBe('companion');
    expect(remoteModel(slot({ model: 'unknown', has_screen: false }))).toBe('companion');
    expect(remoteModel(undefined)).toBe('touch');
  });

  it('reads physical navigation under both of its names', () => {
    expect(physicalNavOn({ physicalNavEnabled: true })).toBe(true);
    expect(physicalNavOn({ physical_nav: 1 })).toBe(true);
    expect(physicalNavOn({ physicalNavEnabled: false, physical_nav: 0 })).toBe(false);
  });
});
