import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi, type Mock } from 'vitest';
import { HubError } from '../../../lib/services/http';
import type { GistStatus } from '../../../lib/services/backup-gist';
import { mockHubHttp } from '../../../test/mock-hub-http';
import GistBackupSection from './GistBackupSection.svelte';

const base: GistStatus = {
  enabled: false,
  schedule: 'daily',
  has_token: false,
  has_passphrase: false,
  owner: '',
  gist_id: '',
  html_url: '',
  auto_keep: 10,
  manual_max: 10,
  manual_count: 0,
  running: false,
  last_try: 0,
  last_ok: 0,
  last_error: '',
  next_auto: 0,
  files: [],
};

const ready: GistStatus = {
  ...base,
  has_token: true,
  has_passphrase: true,
  owner: 'octo',
  gist_id: 'g1',
  html_url: 'https://gist.github.com/g1',
  manual_count: 1,
  last_ok: 1_800_000_000,
  files: [
    {
      name: 'harmony-ng-auto-20270115-080000.json',
      manual: false,
      time: 1_800_000_000,
      size: 40_000,
    },
    {
      name: 'harmony-ng-manual-20270116-080000.json',
      manual: true,
      time: 1_800_086_400,
      size: 41_000,
      label: 'Before the party',
    },
  ],
};

/** post: any answer to a post, whatever arguments it reads */
function setup(
  status: GistStatus,
  post: Mock = vi.fn(async (): Promise<unknown> => ({ ok: true })),
) {
  let current = status;
  const http = mockHubHttp(async () => current, post);
  const onopened = vi.fn();
  render(GistBackupSection, { http, onopened, pollMs: 0 });
  return { http, post, onopened, set: (next: GistStatus) => (current = next) };
}

describe('GistBackupSection', () => {
  it('saves the token and passphrase, checks the passphrase first, and never shows them again', async () => {
    const post = vi.fn(async (): Promise<unknown> => ({ ...ready, files: [] }));
    setup(base, post);
    const token = await screen.findByLabelText('GitHub token');
    expect(screen.getByRole('switch', { name: /Automatic backup/ })).toBeDisabled();
    await userEvent.type(token, 'ghp_0123456789abcdefghij');
    await userEvent.type(screen.getByLabelText('Passphrase'), 'short');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));
    expect(
      await screen.findByText('The passphrase needs at least 8 characters.'),
    ).toBeInTheDocument();
    expect(post).not.toHaveBeenCalled();

    await userEvent.type(screen.getByLabelText('Passphrase'), ' and longer');
    await userEvent.type(screen.getByLabelText('Passphrase again'), 'short and longer');
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));
    await waitFor(() =>
      expect(post).toHaveBeenCalledWith(
        '/api/backup/gist',
        { token: 'ghp_0123456789abcdefghij', passphrase: 'short and longer' },
        expect.anything(),
      ),
    );
    expect(await screen.findByText(/A token is saved \(account octo\)/)).toBeInTheDocument();
    expect((screen.getByLabelText('GitHub token') as HTMLInputElement).value).toBe('');
    expect(screen.getByRole('switch', { name: /Automatic backup/ })).toBeEnabled();
  });

  it('lists the backups newest first, backs up now with a name, restores and deletes', async () => {
    const post = vi.fn(async (path: string): Promise<unknown> => {
      if (path === '/api/backup/gist/restore')
        return { ok: true, bundle: { version: 1, devices: [] } };
      return { ok: true };
    });
    const { onopened } = setup(ready, post);
    const list = await screen.findByRole('list', { name: 'Backups to GitHub (encrypted)' });
    const rows = within(list).getAllByRole('listitem');
    expect(rows[1]).toHaveTextContent('Before the party');
    expect(rows[2]).toHaveTextContent('Automatic backup');
    expect(screen.getByText(/Manual backups: 1 of 10/)).toBeInTheDocument();

    await userEvent.type(screen.getByLabelText(/Name of the backup/), 'New TV');
    await userEvent.click(screen.getByRole('button', { name: 'Back up now' }));
    await waitFor(() =>
      expect(post).toHaveBeenCalledWith('/api/backup/gist/run', { label: 'New TV' }),
    );

    await userEvent.click(within(rows[1]).getByRole('button', { name: 'Restore' }));
    await waitFor(() => expect(onopened).toHaveBeenCalled());
    expect(onopened.mock.calls[0][0].name).toBe('harmony-ng-manual-20270116-080000.json');
    expect(JSON.parse(onopened.mock.calls[0][0].text)).toEqual({ version: 1, devices: [] });

    await userEvent.click(within(rows[2]).getByRole('button', { name: 'Delete' }));
    const dialog = screen.getByRole('alertdialog');
    expect(dialog).toHaveTextContent(/earlier versions/);
    await userEvent.click(within(dialog).getByRole('button', { name: 'Delete' }));
    await waitFor(() =>
      expect(post).toHaveBeenCalledWith(
        '/api/backup/gist/delete',
        { name: 'harmony-ng-auto-20270115-080000.json' },
        expect.anything(),
      ),
    );
  });

  it('says that the whole gist goes with the last backup', async () => {
    setup({ ...ready, files: ready.files.slice(0, 1) });
    await userEvent.click(await screen.findByRole('button', { name: 'Delete' }));
    expect(screen.getByRole('alertdialog')).toHaveTextContent(/the whole gist is deleted/);
  });

  it('asks for the other passphrase of a backup made with one', async () => {
    const post = vi.fn(async (_path: string, body: unknown): Promise<unknown> => {
      if ((body as { passphrase?: string }).passphrase === 'the old passphrase')
        return { ok: true, bundle: { version: 1 } };
      throw new HubError('http', 'this backup was made with another passphrase', { status: 422 });
    });
    const { onopened } = setup(ready, post);
    const list = await screen.findByRole('list', { name: 'Backups to GitHub (encrypted)' });
    await userEvent.click(
      within(within(list).getAllByRole('listitem')[2]).getByRole('button', { name: 'Restore' }),
    );
    const dialog = await screen.findByRole('dialog', { name: 'Another passphrase' });
    await userEvent.type(within(dialog).getByLabelText('Passphrase'), 'the old passphrase');
    await userEvent.click(within(dialog).getByRole('button', { name: 'Restore' }));
    await waitFor(() => expect(onopened).toHaveBeenCalled());
  });

  it('refuses a new manual backup when ten are kept', async () => {
    setup({ ...ready, manual_count: 10 });
    expect(await screen.findByRole('button', { name: 'Back up now' })).toBeDisabled();
    // the banner's text arrives a frame after it is drawn (a live region)
    expect(await screen.findByText(/10 manual backups are kept/)).toBeInTheDocument();
  });

  it('is not shown on firmware without gist backups', async () => {
    const http = mockHubHttp(
      async () => {
        throw new HubError('http', 'Not Found', { status: 404 });
      },
      async () => ({}),
    );
    render(GistBackupSection, { http, onopened: vi.fn(), pollMs: 0 });
    await waitFor(() => expect(http.get).toHaveBeenCalled());
    expect(screen.queryByText('Backups to GitHub (encrypted)')).toBeNull();
  });

  it('keeps polling a running backup after one failed status request', async () => {
    let calls = 0;
    const http = mockHubHttp(
      async () => {
        calls += 1;
        if (calls === 2) throw new HubError('network', 'Cannot reach the Hub');
        return calls < 3 ? { ...ready, running: true } : ready;
      },
      vi.fn(async (): Promise<unknown> => ({ ok: true })),
    );
    render(GistBackupSection, { http, onopened: vi.fn(), pollMs: 5 });
    await waitFor(() => expect(calls).toBeGreaterThanOrEqual(3));
    await waitFor(() => expect(screen.queryByText(/A backup is running/)).not.toBeInTheDocument());
  });

  it('stops polling once it is left, with a status request on its way too', async () => {
    vi.useFakeTimers();
    try {
      let calls = 0;
      const http = mockHubHttp(
        async () => {
          calls += 1;
          await new Promise((resolve) => setTimeout(resolve, 200));
          if (calls === 3) throw new HubError('network', 'Cannot reach the Hub');
          return { ...ready, running: true };
        },
        async () => ({}),
      );
      for (const left of [2, 3]) {
        calls = left - 2;
        const { unmount } = render(GistBackupSection, { http, onopened: vi.fn(), pollMs: 2000 });
        // The first request, its answer, and the poll 2 s later, which `left` = 3 fails.
        await vi.advanceTimersByTimeAsync(2250);
        expect(calls).toBe(left);
        unmount();
        await vi.advanceTimersByTimeAsync(10_000);
        expect(calls).toBe(left);
      }
    } finally {
      vi.useRealTimers();
    }
  });
});
