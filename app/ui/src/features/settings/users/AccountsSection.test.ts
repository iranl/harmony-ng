import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import type { HubAccount } from '../../../lib/services/types';
import { scriptedHub, sent } from '../../../test/scripted-hub';
import AccountsSection from './AccountsSection.svelte';

function renderSection(users: HubAccount[]) {
  const { http, fetch } = scriptedHub({
    'POST /api/users': { ok: true },
    'DELETE /api/users': { ok: true },
  });
  const onchanged = vi.fn(async () => {});
  render(AccountsSection, {
    http,
    accounts: { ok: true, auth_enabled: true, users },
    signedIn: 'alice',
    onchanged,
  });
  return { fetch, onchanged };
}

describe('AccountsSection', () => {
  it('adds an account with the role chosen', async () => {
    const { fetch, onchanged } = renderSection([{ username: 'alice', role: 'admin' }]);

    await userEvent.click(screen.getByRole('button', { name: 'Add an account' }));
    const sheet = screen.getByRole('dialog', { name: 'Add an account' });
    await userEvent.type(within(sheet).getByLabelText('User name'), 'carol');
    await userEvent.type(within(sheet).getByLabelText('Password', { exact: true }), 'pw');
    await userEvent.click(within(sheet).getByRole('radio', { name: /Administrator/ }));
    await userEvent.click(within(sheet).getByRole('button', { name: 'Add' }));

    expect(sent(fetch)).toMatchObject([
      { request: 'POST /api/users', body: { username: 'carol', password: 'pw', role: 'admin' } },
    ]);
    expect(onchanged).toHaveBeenCalledOnce();
  });

  it('never overwrites an account of the same name, nor sends a name the Hub cannot keep', async () => {
    const { fetch } = renderSection([{ username: 'alice', role: 'admin' }]);

    await userEvent.click(screen.getByRole('button', { name: 'Add an account' }));
    const sheet = screen.getByRole('dialog', { name: 'Add an account' });
    const name = within(sheet).getByLabelText('User name');
    await userEvent.type(name, 'alice');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Add' }));
    expect(within(sheet).getByText('An account has this name already.')).toBeInTheDocument();

    await userEvent.clear(name);
    await userEvent.type(name, 'a:b');
    expect(
      within(sheet).getByText('A name can hold only letters, digits and . _ @ + -'),
    ).toBeInTheDocument();
    expect(fetch).not.toHaveBeenCalled();
  });

  it('leaves the signed-in account and the last admin alone, and deletes another once confirmed', async () => {
    const { fetch } = renderSection([
      { username: 'alice', role: 'user' },
      { username: 'root', role: 'admin' },
      { username: 'bob', role: 'user' },
    ]);

    expect(screen.queryByRole('button', { name: 'Options for alice' })).toBeNull();
    expect(screen.queryByRole('button', { name: 'Options for root' })).toBeNull();

    await userEvent.click(screen.getByRole('button', { name: 'Options for bob' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Delete' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Delete bob?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Delete' }));

    expect(sent(fetch).map(({ request }) => request)).toEqual(['DELETE /api/users?username=bob']);
  });

  it('changes the role of another account', async () => {
    const { fetch } = renderSection([
      { username: 'alice', role: 'admin' },
      { username: 'bob', role: 'user' },
    ]);

    await userEvent.click(screen.getByRole('button', { name: 'Options for bob' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Make administrator' }));

    expect(sent(fetch)).toMatchObject([
      { request: 'POST /api/users', body: { username: 'bob', role: 'admin' } },
    ]);
  });
});
