import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import type { AccessToken, UserRole } from '../../../lib/services/types';
import { scriptedHub, sent } from '../../../test/scripted-hub';
import TokensSection from './TokensSection.svelte';

const { copyText } = vi.hoisted(() => ({
  copyText: vi.fn<(text: string) => Promise<boolean>>(async () => true),
}));
vi.mock('../../../lib/components/clipboard', () => ({ copyText }));

function renderSection(role: UserRole, tokens: AccessToken[] = []) {
  const { http, fetch } = scriptedHub({
    'GET /api/auth/tokens': () => ({ ok: true, tokens }),
    'POST /api/auth/tokens': (init: RequestInit) => {
      const body = JSON.parse(String(init.body)) as { name: string; role: UserRole };
      return { ok: true, id: 'tok_new', ...body, token: 'pat_secret' };
    },
    'DELETE /api/auth/tokens': { ok: true },
  });
  render(TokensSection, { http, role });
  return { fetch };
}

const created = (fetch: ReturnType<typeof scriptedHub>['fetch']) =>
  sent(fetch).filter(({ request }) => request === 'POST /api/auth/tokens');

describe('TokensSection', () => {
  it('lists the tokens with their role and owner, and when they were made and used', async () => {
    renderSection('admin', [
      {
        id: 'tok_1',
        name: 'Home Assistant',
        role: 'admin',
        owner: 'alice',
        created_at: 1_765_000_000,
      },
    ]);

    const list = await screen.findByRole('list', { name: 'Access tokens' });
    expect(list).toHaveTextContent('Home Assistant');
    expect(list).toHaveTextContent('Administrator · of alice · made');
    expect(list).toHaveTextContent('never used');
  });

  it('makes a token with the role chosen and shows it once, until copied', async () => {
    const { fetch } = renderSection('admin');

    await userEvent.click(await screen.findByRole('button', { name: /Make an access token/ }));
    const sheet = screen.getByRole('dialog', { name: 'Make an access token' });
    await userEvent.type(within(sheet).getByLabelText('Name'), 'Node-RED');
    await userEvent.click(within(sheet).getByRole('radio', { name: /Administrator/ }));
    await userEvent.click(within(sheet).getByRole('button', { name: 'Make' }));

    expect(created(fetch)[0].body).toEqual({ name: 'Node-RED', role: 'admin' });
    const shown = screen.getByRole('dialog', { name: 'Access token made' });
    expect(within(shown).getByLabelText('Access token')).toHaveValue('pat_secret');

    await userEvent.click(within(shown).getByRole('button', { name: 'Copy' }));

    expect(copyText).toHaveBeenCalledWith('pat_secret');
    expect(screen.queryByDisplayValue('pat_secret')).toBeNull();
  });

  it('keeps the token on screen when the clipboard refuses it', async () => {
    copyText.mockResolvedValueOnce(false);
    renderSection('user');

    await userEvent.click(await screen.findByRole('button', { name: /Make an access token/ }));
    await userEvent.type(screen.getByLabelText('Name'), 'Phone');
    await userEvent.click(screen.getByRole('button', { name: 'Make' }));
    await userEvent.click(screen.getByRole('button', { name: 'Copy' }));

    expect(screen.getByRole('alert')).toHaveTextContent('select the token and copy it yourself');
    expect(screen.getByDisplayValue('pat_secret')).toBeInTheDocument();
  });

  it('gives the user role no role to choose: its tokens are always user', async () => {
    const { fetch } = renderSection('user');

    await userEvent.click(await screen.findByRole('button', { name: /Make an access token/ }));
    const sheet = screen.getByRole('dialog', { name: 'Make an access token' });
    expect(within(sheet).queryByRole('radio')).toBeNull();
    await userEvent.type(within(sheet).getByLabelText('Name'), 'Phone');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Make' }));

    expect(created(fetch)[0].body).toEqual({ name: 'Phone', role: 'user' });
  });

  it('revokes a token once confirmed', async () => {
    const { fetch } = renderSection('admin', [{ id: 'tok_1', name: 'Old script', role: 'user' }]);

    await userEvent.click(await screen.findByRole('button', { name: 'Revoke Old script' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Revoke Old script?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Revoke' }));

    expect(sent(fetch).map(({ request }) => request)).toContain('DELETE /api/auth/tokens?id=tok_1');
  });
});
