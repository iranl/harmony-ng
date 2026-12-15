import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { AccessCheck } from '../../../lib/services/access-check.svelte';
import { reply, scriptedHub, sent } from '../../../test/scripted-hub';
import AccessCheckSection from './AccessCheckSection.svelte';

function renderSection() {
  const { http, fetch } = scriptedHub({
    // Deleted with its account already: one already gone counts as deleted.
    'DELETE /api/auth/tokens': reply(404, { ok: false, error: 'Token not found' }),
    'DELETE /api/users': { ok: true },
  });
  const check = new AccessCheck();
  check.set({
    users: [
      { username: 'admin', role: 'admin' },
      { username: 'guest', role: 'admin' },
    ],
    tokens: [
      { id: 'tok_1', name: 'Old script', owner: 'ghost', role: 'admin', owner_missing: true },
    ],
  });
  const onchanged = vi.fn(async () => {});
  render(AccessCheckSection, { http, check, signedIn: 'admin', onchanged });
  return { fetch, check, onchanged };
}

describe('AccessCheckSection', () => {
  it('opens by itself with every account and token but the one signed in', () => {
    renderSection();

    const sheet = screen.getByRole('dialog', { name: 'Check accounts and access tokens' });
    const rows = within(sheet).getAllByRole('listitem');
    expect(rows.map((row) => row.textContent?.replace(/\s+/g, ' ').trim())).toEqual([
      'Account guest (Administrator) Delete',
      'Access token Old script (Administrator, account gone) Delete',
    ]);
  });

  it('deletes what the user does not know, counting one already gone as deleted', async () => {
    const { fetch, check, onchanged } = renderSection();

    await userEvent.click(screen.getByRole('button', { name: /Delete Access token Old script/ }));
    await userEvent.click(screen.getByRole('button', { name: /Delete Account guest/ }));

    expect(sent(fetch).map(({ request }) => request)).toEqual([
      'DELETE /api/auth/tokens?id=tok_1',
      'DELETE /api/users?username=guest',
    ]);
    expect(onchanged).toHaveBeenCalledTimes(2);
    expect(check.list?.tokens).toEqual([]);
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('keeps all, which puts the list away', async () => {
    const { check } = renderSection();

    await userEvent.click(screen.getByRole('button', { name: 'Keep all' }));

    expect(check.list).toBeNull();
    expect(screen.queryByRole('dialog')).toBeNull();
    expect(screen.queryByRole('status')).toBeNull();
  });

  it('opens again from the banner while something is left', async () => {
    renderSection();

    await userEvent.click(screen.getByRole('button', { name: 'Close' }));
    expect(screen.queryByRole('dialog')).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Check' }));

    expect(screen.getByRole('dialog', { name: 'Check accounts and access tokens' })).toBeVisible();
  });
});
