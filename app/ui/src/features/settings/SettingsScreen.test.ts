import { render, screen, within } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import type { SessionStatus } from '../../lib/services/session.svelte';
import type { RfSlot, RfStatusEvent, UserRole } from '../../lib/services/types';
import { rfStatusFixture, rfStatusStoppedFixture } from '../../test/fixtures/rfStatus';
import SettingsScreen from './SettingsScreen.svelte';

function renderScreen(
  status: SessionStatus,
  username: string | null = null,
  role: UserRole | null = null,
) {
  render(SettingsScreen, { session: { status, username, role } });
  return within(screen.getByRole('list', { name: 'Settings' }));
}

function remotesRow(rfStatus: RfStatusEvent | null): HTMLElement {
  render(SettingsScreen, {
    session: { status: 'open', username: null, role: 'admin' },
    hub: { rfStatus },
  });
  return screen.getByRole('link', { name: /Remotes/ });
}

const [ultimate, companion] = rfStatusFixture.slots as [RfSlot, RfSlot];

const hrefs = (list: ReturnType<typeof renderScreen>) =>
  list.getAllByRole('link').map((link) => link.getAttribute('href'));

describe('SettingsScreen', () => {
  it('lists the pages of docs/UI_DESIGN.md 7.6 in order, each a link to its page', () => {
    const list = renderScreen('unknown');

    const links = list.getAllByRole('link');
    expect(links.map((link) => link.getAttribute('href'))).toEqual(
      [
        'hub',
        'remotes',
        'bluetooth',
        'integrations',
        'network',
        'plugins',
        'users',
        'backup',
        'system',
        'hubs',
        'app',
      ].map((id) => `#/settings/${id}`),
    );
    expect(links[6]).toHaveTextContent('Users and access');
  });

  it.each<[SessionStatus, string | null, string]>([
    ['signed-in', 'alice', 'Signed in as alice'],
    ['open', null, 'Sign-in is off'],
  ])('shows the %s account on the Users and access row', (status, username, text) => {
    const list = renderScreen(status, username);

    expect(list.getByRole('link', { name: /Users and access/ })).toHaveTextContent(text);
  });

  it.each<[string, RfStatusEvent | null, RegExp]>([
    ['before the Hub sent it', null, /^Remotes$/],
    ['with the RF service off', rfStatusStoppedFixture, /RF service off$/],
    ['without a remote', { ...rfStatusFixture, slots: [] }, /No remote paired$/],
    [
      'for one remote',
      { ...rfStatusFixture, slots: [ultimate] },
      /Harmony Ultimate · 87% · In sync$/,
    ],
    ['for a remote without a screen', { ...rfStatusFixture, slots: [companion] }, /Companion$/],
    [
      'leaving a USB dongle out',
      { ...rfStatusFixture, slots: [ultimate, { ...companion, model: 'usb_dongle' }] },
      /Harmony Ultimate · 87% · In sync$/,
    ],
    [
      'for several remotes',
      { ...rfStatusFixture, slots: [ultimate, { ...companion, in_sync: false }] },
      /2 remotes · Update pending$/,
    ],
  ])('sums up the RF remotes on their row %s', (_, rfStatus, text) => {
    expect(remotesRow(rfStatus)).toHaveTextContent(text);
  });

  it('says nothing about the account before the Hub answered', () => {
    const list = renderScreen('unknown');

    expect(list.getByRole('link', { name: /Users and access/ })).toHaveTextContent(
      /^Users and access$/,
    );
  });

  it('shows the user role only the pages it may open, without badges', () => {
    const list = renderScreen('signed-in', 'guest', 'user');

    expect(hrefs(list)).toEqual(['#/settings/users', '#/settings/app']);
    expect(list.queryByText('Admin')).toBeNull();
  });

  it('marks the admin-only pages for a signed-in admin', () => {
    const list = renderScreen('signed-in', 'alice', 'admin');

    expect(hrefs(list)).toHaveLength(11);
    expect(list.getByRole('link', { name: /^Network/ })).toHaveTextContent('Admin');
    expect(list.getByRole('link', { name: /^Users and access/ })).not.toHaveTextContent('Admin');
    expect(list.getByRole('link', { name: /^App/ })).not.toHaveTextContent('Admin');
  });

  it('marks nothing when sign-in is off, as everybody is admin', () => {
    const list = renderScreen('open', 'admin', 'admin');

    expect(hrefs(list)).toHaveLength(11);
    expect(list.queryByText('Admin')).toBeNull();
  });
});
