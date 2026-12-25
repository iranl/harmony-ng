import { afterEach, beforeEach, describe, expect, it } from 'vitest';
import { LOCALES, setLocale } from '../../lib/i18n/index.svelte';
import type { RfPendingChange, RfStatus } from '../../lib/services/types';
import { rfStatusFixture } from '../../test/fixtures/rfStatus';
import { pendingChanges } from './pending-changes';

const device = (name: string, action: RfPendingChange['action'] = 'changed'): RfPendingChange => ({
  kind: 'device',
  action,
  id: '1',
  name,
});
const settings = (...fields: string[]): RfPendingChange => ({
  kind: 'remote_settings',
  action: 'changed',
  slot: 2,
  fields,
});
const status = (changes: RfPendingChange[], omitted = 0): RfStatus => ({
  ...rfStatusFixture,
  sync_pending_changes: changes,
  sync_pending_changes_omitted: omitted,
});

describe('pendingChanges', () => {
  beforeEach(() => setLocale('en'));
  afterEach(() => setLocale('en'));

  it('names each kind of change', () => {
    const changes = [
      device('Amplifier', 'added'),
      { ...device('Lamp', 'removed'), kind: 'ha_device' },
      { ...device('Movie', 'added'), kind: 'activity' },
      { kind: 'remote_buttons', action: 'changed', slot: 1 } as const,
      settings('brightness', 'theme'),
    ];
    const texts = [
      'Amplifier added',
      'Lamp removed',
      'Movie activity added',
      'Button map (Slot 1)',
      'Brightness, Theme (Slot 2)',
    ];
    expect(changes.map((change) => pendingChanges(status([change])))).toEqual(
      texts.map((summary) => ({ summary, all: [] })),
    );
    expect(pendingChanges(status(changes))).toEqual({
      summary: 'Amplifier added · Lamp removed · Movie activity added · 2 more changes',
      all: texts,
    });
  });

  it('names many settings in the full list only', () => {
    expect(pendingChanges(status([settings('brightness', 'theme', 'language')]))).toEqual({
      summary: 'Remote settings (Slot 2)',
      all: ['Brightness, Theme, Language (Slot 2)'],
    });
  });

  it('says so when a changed setting has no label', () => {
    const summary = (...fields: string[]) => pendingChanges(status([settings(...fields)]));
    expect(summary('usbEth')).toEqual({ summary: 'Remote settings (Slot 2)', all: [] });
    expect(summary('usbEth', 'brightness')).toEqual({
      summary: 'Brightness, other settings (Slot 2)',
      all: [],
    });
    expect(summary('brightness', 'usbEth', 'navToggleKey')).toEqual({
      summary: 'Remote settings (Slot 2)',
      all: ['Brightness, other settings (Slot 2)'],
    });
  });

  it('counts what the Hub left out and a kind it does not know', () => {
    const later: RfPendingChange = { kind: 'theme', action: 'added', name: 'Dusk' };
    expect(pendingChanges(status([later, device('TV')], 4))).toEqual({
      summary: 'TV changed · 5 more changes',
      all: ['TV changed', '5 more changes'],
    });
    expect(pendingChanges(status([later]))).toBeNull();
  });

  it('counts an action it does not know, and a thing without a name goes by its id', () => {
    const unnamed: RfPendingChange = {
      kind: 'activity',
      action: 'removed',
      id: '38290111',
      name: '',
    };
    expect(pendingChanges(status([device('TV', 'moved'), unnamed]))).toEqual({
      summary: '38290111 activity removed · 1 more change',
      all: ['38290111 activity removed', '1 more change'],
    });
    expect(pendingChanges(status([{ kind: 'device', action: 'changed' }]))).toBeNull();
  });

  it('is null without a list: an older Hub, or nothing a remote would notice', () => {
    expect(pendingChanges(null)).toBeNull();
    expect(pendingChanges(rfStatusFixture)).toBeNull();
    expect(pendingChanges(status([]))).toBeNull();
  });

  it('keeps every name in every language', async () => {
    for (const { code } of LOCALES) {
      await setLocale(code);
      for (const action of ['added', 'changed', 'removed'] as const) {
        const text = pendingChanges(
          status([device('Zz TV', action), { ...device('Zz Movie', action), kind: 'activity' }]),
        )?.summary;
        expect(text, `${code} ${action}`).toMatch(/Zz TV.* · .*Zz Movie/);
      }
    }
  });
});
