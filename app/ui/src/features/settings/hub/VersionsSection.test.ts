import { render, screen, within } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import { rfStatusFixture } from '../../../test/fixtures/rfStatus';
import VersionsSection from './VersionsSection.svelte';

describe('VersionsSection', () => {
  it('lists the versions the Hub reports and those of its active remotes', () => {
    render(VersionsSection, {
      status: {
        current_version: '4.0.0',
        commit: 'abc1234',
        fw_version: '4.15.206',
        rf_version: '',
      },
      rf: {
        slots: [
          rfStatusFixture.slots[0],
          { ...rfStatusFixture.slots[1], sw_version: 'unknown' },
          { ...rfStatusFixture.slots[0], slot: 3, active: false, sw_version: '1.0' },
        ],
      },
    });
    const list = within(screen.getByRole('list', { name: 'Versions' }));
    const rows = list
      .getAllByRole('listitem')
      .map((row) => row.textContent?.replace(/\s+/g, ' ').trim());
    expect(rows).toEqual([
      'Hub software 4.0.0',
      `Web app ${__APP_VERSION__}`,
      'Commit abc1234',
      'System 4.15.206',
      'Remote 1, Harmony Ultimate 2.4.2',
    ]);
  });
});
