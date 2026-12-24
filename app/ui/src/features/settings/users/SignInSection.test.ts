import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import type { HubAccounts } from '../../../lib/services/types';
import { scriptedHub, sent } from '../../../test/scripted-hub';
import SignInSection from './SignInSection.svelte';

const toCheck = { users: [{ username: 'guest', role: 'admin' }] };

function renderSection(accounts: HubAccounts, status: 'open' | 'signed-in' = 'open') {
  const { http, fetch } = scriptedHub({
    'POST /api/system-action': (init: RequestInit) => {
      const on = (JSON.parse(String(init.body)) as { authEnabled?: boolean }).authEnabled;
      return {
        ok: true,
        auth_enabled: on ?? accounts.auth_enabled,
        ...(on ? { to_check: toCheck } : {}),
      };
    },
  });
  const session = {
    status,
    username: 'admin',
    signIn: vi.fn(async () => {}),
    refresh: vi.fn(async () => {}),
  };
  const check = { set: vi.fn() };
  const onchanged = vi.fn(async () => {});
  render(SignInSection, { http, session, check, accounts, onchanged });
  return { fetch, session, check, onchanged };
}

describe('SignInSection', () => {
  it('turns sign-in on with an admin password, signs in again with it, and keeps the list to check', async () => {
    const { fetch, session, check, onchanged } = renderSection({
      ok: true,
      auth_enabled: false,
      users: [],
    });

    await userEvent.click(screen.getByRole('switch', { name: 'Require sign-in' }));
    const sheet = screen.getByRole('dialog', { name: 'Turn on sign-in' });
    await userEvent.click(within(sheet).getByRole('button', { name: 'Turn on' }));
    expect(within(sheet).getByText('Enter a password.')).toBeInTheDocument();
    expect(fetch).not.toHaveBeenCalled();

    await userEvent.type(within(sheet).getByLabelText('Password', { exact: true }), 'secret');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Turn on' }));

    expect(sent(fetch)[0].body).toEqual({
      action: 'auth',
      authEnabled: true,
      authUsername: 'admin',
      authPassword: 'secret',
    });
    expect(check.set).toHaveBeenCalledWith(toCheck);
    expect(session.signIn).toHaveBeenCalledWith('admin', 'secret');
    expect(onchanged).toHaveBeenCalledOnce();
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('changes the password of an admin whose stored name breaks the name rule', async () => {
    const { fetch } = renderSection({
      ok: true,
      auth_enabled: false,
      users: [{ username: 'my admin', role: 'admin' }],
    });

    await userEvent.click(screen.getByRole('switch', { name: 'Require sign-in' }));
    const sheet = screen.getByRole('dialog', { name: 'Turn on sign-in' });
    await userEvent.type(within(sheet).getByLabelText('Password', { exact: true }), 'secret');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Turn on' }));

    expect(sent(fetch)[0].body).toMatchObject({
      authUsername: 'my admin',
      authPassword: 'secret',
    });
  });

  it('puts the switch back when turning on is cancelled', async () => {
    const { fetch } = renderSection({ ok: true, auth_enabled: false, users: [] });
    const toggle = screen.getByRole('switch', { name: 'Require sign-in' });

    await userEvent.click(toggle);
    await userEvent.click(screen.getByRole('button', { name: 'Close' }));

    expect(toggle).not.toBeChecked();
    expect(fetch).not.toHaveBeenCalled();
  });

  it('turns sign-in off only once confirmed', async () => {
    const accounts: HubAccounts = {
      ok: true,
      auth_enabled: true,
      users: [{ username: 'admin', role: 'admin' }],
    };
    const { fetch, session } = renderSection(accounts, 'signed-in');

    await userEvent.click(screen.getByRole('switch', { name: 'Require sign-in' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Turn off sign-in?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Turn off' }));

    expect(sent(fetch)[0].body).toEqual({ action: 'auth', authEnabled: false });
    expect(session.refresh).toHaveBeenCalledOnce();
  });

  it("changes the signed-in admin's password and signs in again with it", async () => {
    const { fetch, session } = renderSection(
      { ok: true, auth_enabled: true, users: [{ username: 'admin', role: 'admin' }] },
      'signed-in',
    );

    await userEvent.click(screen.getByRole('button', { name: 'Change admin' }));
    const sheet = screen.getByRole('dialog', { name: 'Administrator account' });
    await userEvent.type(within(sheet).getByLabelText('Password', { exact: true }), 'n3w');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Save' }));

    expect(sent(fetch)[0].body).toEqual({
      action: 'auth',
      authUsername: 'admin',
      authPassword: 'n3w',
    });
    expect(session.signIn).toHaveBeenCalledWith('admin', 'n3w');
  });
});
