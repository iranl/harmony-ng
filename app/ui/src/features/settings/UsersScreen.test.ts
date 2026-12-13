import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import type { SessionStatus } from '../../lib/services/session.svelte';
import type { UserRole } from '../../lib/services/types';
import UsersScreen from './UsersScreen.svelte';

function renderScreen(status: SessionStatus, username: string | null, role: UserRole | null) {
  const signOut = vi.fn(async () => {});
  render(UsersScreen, { session: { status, username, role, signOut } });
  return signOut;
}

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
    const signOut = renderScreen('signed-in', 'alice', 'admin');

    await userEvent.click(screen.getByRole('button', { name: 'Sign out' }));
    const dialog = screen.getByRole('dialog', { name: 'Sign out?' });
    expect(signOut).not.toHaveBeenCalled();

    await userEvent.click(within(dialog).getByRole('button', { name: 'Sign out' }));

    expect(signOut).toHaveBeenCalledOnce();
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('keeps the session when the dialog is cancelled', async () => {
    const signOut = renderScreen('signed-in', 'alice', 'admin');

    await userEvent.click(screen.getByRole('button', { name: 'Sign out' }));
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));

    expect(signOut).not.toHaveBeenCalled();
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('offers no sign-out when sign-in is off on the Hub', () => {
    renderScreen('open', 'admin', 'admin');

    expect(screen.getByRole('list', { name: 'Account' })).toHaveTextContent('Sign-in is off');
    expect(screen.queryByRole('button', { name: 'Sign out' })).toBeNull();
  });

  it('shows no account before the Hub answered', () => {
    renderScreen('unknown', null, null);

    expect(screen.queryByRole('list', { name: 'Account' })).toBeNull();
  });
});
