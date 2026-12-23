import { render, screen, within } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import type { SessionStatus } from '../../lib/services/session.svelte';
import type { UserRole } from '../../lib/services/types';
import { mockHubHttp } from '../../test/mock-hub-http';
import SettingsScreen from './SettingsScreen.svelte';

function renderScreen(
  status: SessionStatus,
  username: string | null = null,
  role: UserRole | null = null,
) {
  render(SettingsScreen, { session: { status, username, role } });
  return within(screen.getByRole('list', { name: 'Settings' }));
}

const hrefs = (list: ReturnType<typeof renderScreen>) =>
  list.getAllByRole('link').map((link) => link.getAttribute('href'));

describe('SettingsScreen', () => {
  it('lists the pages of docs/UI_DESIGN.md 7.6 in order, each a link to its page', () => {
    const list = renderScreen('unknown');

    const links = list.getAllByRole('link');
    expect(links.map((link) => link.getAttribute('href'))).toEqual(
      [
        'hub',
        'updates',
        'remotes',
        'bluetooth',
        'integrations',
        'network',
        'plugins',
        'icons',
        'users',
        'backup',
        'system',
        'hubs',
        'app',
      ].map((id) => `#/settings/${id}`),
    );
    expect(links[8]).toHaveTextContent('Users and access');
  });

  it.each<[SessionStatus, string | null, string]>([
    ['signed-in', 'alice', 'Signed in as alice'],
    ['open', null, 'Sign-in is off'],
  ])('shows the %s account on the Users and access row', (status, username, text) => {
    const list = renderScreen(status, username);

    expect(list.getByRole('link', { name: /Users and access/ })).toHaveTextContent(text);
  });

  it('says nothing about the account before the Hub answered', () => {
    const list = renderScreen('unknown');

    expect(list.getByRole('link', { name: /Users and access/ })).toHaveTextContent(
      /^Users and access$/,
    );
  });

  it('shows the user role only the pages it may open, without badges', () => {
    const list = renderScreen('signed-in', 'guest', 'user');

    expect(hrefs(list)).toEqual(['#/settings/users', '#/settings/hubs', '#/settings/app']);
    expect(list.queryByText('Admin')).toBeNull();
  });

  it('marks the admin-only pages for a signed-in admin', () => {
    const list = renderScreen('signed-in', 'alice', 'admin');

    expect(hrefs(list)).toHaveLength(13);
    expect(list.getByRole('link', { name: /^Network/ })).toHaveTextContent('Admin');
    expect(list.getByRole('link', { name: /^Custom icons/ })).toHaveTextContent('Admin');
    expect(list.getByRole('link', { name: /^Users and access/ })).not.toHaveTextContent('Admin');
    expect(list.getByRole('link', { name: /^App/ })).not.toHaveTextContent('Admin');
  });

  it('marks nothing when sign-in is off, as everybody is admin', () => {
    const list = renderScreen('open', 'admin', 'admin');

    expect(hrefs(list)).toHaveLength(13);
    expect(list.queryByText('Admin')).toBeNull();
  });

  it('reads the status lines once for an admin and shows each under its page', () => {
    const status = {
      lines: { hub: 'Test Hub · 4.0.0 · Update available' },
      load: vi.fn(),
      connected: true,
    };
    render(SettingsScreen, { session: { status: 'open', username: null, role: 'admin' }, status });
    const list = within(screen.getByRole('list', { name: 'Settings' }));

    expect(list.getAllByRole('link')[0]).toHaveTextContent('Test Hub · 4.0.0 · Update available');
    expect(status.load).toHaveBeenCalledTimes(1);
  });

  it('reads nothing for a user who cannot open those pages', () => {
    const status = { lines: {}, load: vi.fn(), connected: true };
    render(SettingsScreen, {
      session: { status: 'signed-in', username: 'guest', role: 'user' },
      status,
    });

    expect(status.load).not.toHaveBeenCalled();
  });

  it('waits for the Hub to answer before reading the status lines', async () => {
    const session = { status: 'open', username: null, role: 'admin' } as const;
    const load = vi.fn();
    const { rerender } = render(SettingsScreen, {
      session,
      status: { lines: {}, load, connected: false },
    });
    expect(load).not.toHaveBeenCalled();

    await rerender({ session, status: { lines: {}, load, connected: true } });
    expect(load).toHaveBeenCalledTimes(1);
  });

  it('hides network setup and absent RF/BT sections on generic Linux', async () => {
    const http = mockHubHttp(
      async (path: string) => {
        if (path === '/api/system-info') {
          return {
            ok: true,
            platform: 'linux',
            capabilities: { ir_tx: false, ir_rx: true, rf: false, bt: false },
          };
        }
        return {};
      },
      async () => ({}),
    );
    render(SettingsScreen, {
      session: { status: 'open', username: null, role: 'admin' },
      status: { lines: {}, load: vi.fn(), connected: true },
      http,
    });
    const list = within(screen.getByRole('list', { name: 'Settings' }));

    await vi.waitFor(() => {
      expect(list.queryByRole('link', { name: /^Network/ })).toBeNull();
      expect(list.queryByRole('link', { name: /^Remotes/ })).toBeNull();
      expect(list.queryByRole('link', { name: /^Bluetooth/ })).toBeNull();
    });
    expect(list.getByRole('link', { name: /^System/ })).toBeInTheDocument();
  });
});
