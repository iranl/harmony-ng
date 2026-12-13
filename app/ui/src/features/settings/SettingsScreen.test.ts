import { render, screen, within } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import type { SessionStatus } from '../../lib/services/session.svelte';
import SettingsScreen from './SettingsScreen.svelte';

function renderScreen(status: SessionStatus, username: string | null = null) {
  render(SettingsScreen, { session: { status, username } });
  return within(screen.getByRole('list', { name: 'Settings' }));
}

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

  it('says nothing about the account before the Hub answered', () => {
    const list = renderScreen('unknown');

    expect(list.getByRole('link', { name: /Users and access/ })).toHaveTextContent(
      /^Users and access$/,
    );
  });
});
