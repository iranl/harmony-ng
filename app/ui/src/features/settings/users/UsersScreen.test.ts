import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { AccessCheck } from '../../../lib/services/access-check.svelte';
import type { SessionStatus } from '../../../lib/services/session.svelte';
import type { HubAccount, UserRole } from '../../../lib/services/types';
import { scriptedHub } from '../../../test/scripted-hub';
import UsersScreen from './UsersScreen.svelte';

const accounts: HubAccount[] = [
  { username: 'alice', role: 'admin' },
  { username: 'bob', role: 'user' },
];

function renderScreen(
  status: SessionStatus,
  username: string | null,
  role: UserRole | null,
  check = new AccessCheck(),
) {
  const session = {
    status,
    username,
    role,
    signIn: vi.fn(async () => {}),
    signOut: vi.fn(async () => {}),
    refresh: vi.fn(async () => {}),
  };
  const { http, fetch } = scriptedHub({
    'GET /api/users': { ok: true, auth_enabled: status === 'signed-in', users: accounts },
    'GET /api/auth/tokens': { ok: true, tokens: [{ id: 'tok_1', name: 'Script', role: 'user' }] },
    'GET /api/ssh-keys': { ok: true, auth_enabled: status === 'signed-in', max_keys: 32, keys: [] },
  });
  render(UsersScreen, { session, http, check });
  return { signOut: session.signOut, fetch };
}

const asked = (fetch: ReturnType<typeof scriptedHub>['fetch']) =>
  fetch.mock.calls.map(([url, init]) => `${init.method} ${new URL(url).pathname}`);

describe('UsersScreen', () => {
  it.each<[UserRole, string]>([
    ['admin', 'Administrator'],
    ['user', 'User'],
  ])('shows the signed-in account and its %s role', (role, roleText) => {
    renderScreen('signed-in', 'alice', role);

    const account = screen.getByRole('list', { name: 'Account' });
    expect(account).toHaveTextContent('alice');
    expect(account).toHaveTextContent(roleText);
  });

  it('signs out only once confirmed', async () => {
    const { signOut } = renderScreen('signed-in', 'alice', 'admin');

    await userEvent.click(screen.getByRole('button', { name: 'Sign out' }));
    const dialog = screen.getByRole('dialog', { name: 'Sign out?' });
    expect(signOut).not.toHaveBeenCalled();

    await userEvent.click(within(dialog).getByRole('button', { name: 'Sign out' }));

    expect(signOut).toHaveBeenCalledOnce();
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('keeps the session when the dialog is cancelled', async () => {
    const { signOut } = renderScreen('signed-in', 'alice', 'admin');

    await userEvent.click(screen.getByRole('button', { name: 'Sign out' }));
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));

    expect(signOut).not.toHaveBeenCalled();
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('gives an admin the sign-in switch, the accounts, every token and the SSH keys', async () => {
    const { fetch } = renderScreen('signed-in', 'alice', 'admin');

    expect(await screen.findByRole('switch', { name: 'Require sign-in' })).toBeChecked();
    expect(screen.getByRole('list', { name: 'Accounts' })).toHaveTextContent('bob');
    expect(await screen.findByRole('list', { name: 'Access tokens' })).toHaveTextContent('Script');
    expect(asked(fetch).sort()).toEqual([
      'GET /api/auth/oidc/config',
      'GET /api/auth/tokens',
      'GET /api/ssh-keys',
      'GET /api/users',
    ]);
  });

  it('gives the user role its account and its own tokens only, and never asks for the accounts', async () => {
    const { fetch } = renderScreen('signed-in', 'bob', 'user');

    expect(await screen.findByRole('list', { name: 'Access tokens' })).toHaveTextContent('Script');
    expect(screen.queryByRole('switch')).toBeNull();
    expect(screen.queryByRole('list', { name: 'Accounts' })).toBeNull();
    expect(asked(fetch)).toEqual(['GET /api/auth/tokens']);
  });

  it('keeps the accounts to check from the user role, which cannot delete them', async () => {
    const check = new AccessCheck();
    check.set({ users: [{ username: 'guest', role: 'admin' }] });
    renderScreen('signed-in', 'bob', 'user', check);

    expect(await screen.findByRole('list', { name: 'Access tokens' })).toBeVisible();
    expect(screen.queryByRole('button', { name: 'Check' })).toBeNull();
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('offers to turn sign-in on, and no tokens, while it is off on the Hub', async () => {
    renderScreen('open', 'admin', 'admin');

    expect(screen.getByRole('list', { name: 'Account' })).toHaveTextContent('Sign-in is off');
    expect(screen.queryByRole('button', { name: 'Sign out' })).toBeNull();
    expect(await screen.findByRole('switch', { name: 'Require sign-in' })).not.toBeChecked();
    expect(screen.getByText('Access tokens can be made once sign-in is on.')).toBeInTheDocument();
  });

  it('shows no account before the Hub answered', () => {
    renderScreen('unknown', null, null);

    expect(screen.queryByRole('list', { name: 'Account' })).toBeNull();
  });
});
