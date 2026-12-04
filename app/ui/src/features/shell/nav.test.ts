import { describe, expect, it } from 'vitest';
import { t } from '../../lib/i18n/index.svelte';
import { tabs } from './nav';

describe('navigation tabs', () => {
  it('lists the four destinations in bar order', () => {
    expect(tabs.map((tab) => [tab.id, tab.href])).toEqual([
      ['remote', '#/remote'],
      ['activities', '#/activities'],
      ['devices', '#/devices'],
      ['settings', '#/settings'],
    ]);
  });

  it('translates every tab label', () => {
    expect(tabs.map((tab) => t(tab.labelKey))).toEqual([
      'Remote',
      'Activities',
      'Devices',
      'Settings',
    ]);
  });
});
