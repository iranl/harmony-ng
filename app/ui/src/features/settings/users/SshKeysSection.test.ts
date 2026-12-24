import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';
import type { SshKey } from '../../../lib/services/types';
import { reply, scriptedHub, sent } from '../../../test/scripted-hub';
import SshKeysSection from './SshKeysSection.svelte';
import { sshKeyProblem, sshKeyRemoveProblem } from './ssh-keys';

const laptop: SshKey = {
  type: 'ssh-ed25519',
  fingerprint: 'SHA256:/LJM77MPUAkXNWDuX7KyN6HF1UBUxLYxoHqGQ+7ac3I',
  comment: 'me@laptop',
};
const desktop: SshKey = {
  type: 'ssh-ed25519',
  fingerprint: 'SHA256:hQ3AY11Ww5Smq4oIvxEBjpOGI62UgrEqOSFCzaiwDss',
  comment: 'desktop',
};
const rsa: SshKey = {
  type: 'ssh-rsa',
  fingerprint: 'SHA256:dnaJYb2Yqi+oLvYPuXOLK++FXDYbONMOrQQ3wc5JNCI',
  comment: '',
};
const pasted =
  'ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAID8ANsRz0sa7zp2505InbtKU6qVC2i43tb+QQjGVxM5r desktop';

function renderSection(keys: SshKey[], authEnabled = true, post?: () => unknown) {
  const { http, fetch } = scriptedHub({
    'GET /api/ssh-keys': () => ({ ok: true, auth_enabled: authEnabled, max_keys: 32, keys }),
    'POST /api/ssh-keys': post ?? (() => reply(201, { ok: true, key: desktop })),
    'DELETE /api/ssh-keys': { ok: true },
  });
  render(SshKeysSection, { http });
  return { fetch };
}

describe('SshKeysSection', () => {
  it('lists keys by comment, type and fingerprint; marks types the server refuses', async () => {
    renderSection([laptop, rsa]);

    const list = await screen.findByRole('list', { name: 'SSH keys' });
    expect(list).toHaveTextContent('me@laptop');
    expect(list).toHaveTextContent(`ssh-ed25519 · ${laptop.fingerprint}`);
    expect(list).toHaveTextContent(`${rsa.fingerprint} · not taken by the Hub’s SSH server`);
  });

  it('adds a pasted key once it looks like one', async () => {
    const { fetch } = renderSection([laptop]);

    await userEvent.click(await screen.findByRole('button', { name: /Add an SSH key/ }));
    const sheet = screen.getByRole('dialog', { name: 'Add an SSH key' });
    await userEvent.type(within(sheet).getByLabelText('Public key'), 'from="x" ssh-ed25519 AAAA');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Add' }));
    expect(within(sheet).getByText(/Start with the key type/)).toBeInTheDocument();
    expect(sent(fetch).some(({ request }) => request.startsWith('POST'))).toBe(false);

    await userEvent.clear(within(sheet).getByLabelText('Public key'));
    await userEvent.type(within(sheet).getByLabelText('Public key'), pasted);
    await userEvent.click(within(sheet).getByRole('button', { name: 'Add' }));

    const posted = sent(fetch).filter(({ request }) => request === 'POST /api/ssh-keys');
    expect(posted.map(({ body }) => body)).toEqual([{ key: pasted }]);
  });

  it('shows the Hub’s reason when it refuses a key', async () => {
    renderSection([laptop], true, () =>
      reply(409, { ok: false, error: 'This key is already authorized' }),
    );

    await userEvent.click(await screen.findByRole('button', { name: /Add an SSH key/ }));
    await userEvent.type(screen.getByLabelText('Public key'), pasted);
    await userEvent.click(screen.getByRole('button', { name: 'Add' }));

    expect(await screen.findByText('This key is already authorized')).toBeInTheDocument();
  });

  it('removes a key by its fingerprint once confirmed', async () => {
    const { fetch } = renderSection([laptop, desktop]);

    await userEvent.click(await screen.findByRole('button', { name: 'Remove desktop' }));
    const dialog = screen.getByRole('alertdialog', {
      name: `Remove desktop (${desktop.fingerprint})?`,
    });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Remove' }));

    expect(sent(fetch).map(({ request }) => request)).toContain(
      `DELETE /api/ssh-keys?fingerprint=${encodeURIComponent(desktop.fingerprint)}`,
    );
  });

  it('keeps the last Ed25519 key, the only type the Hub’s SSH server takes', async () => {
    renderSection([laptop, rsa]);

    expect(await screen.findByRole('button', { name: 'Remove me@laptop' })).toBeDisabled();
    expect(screen.getByRole('button', { name: `Remove ${rsa.type}` })).toBeEnabled();
    // the reason is text in the row, not only a hover title of a button that takes no focus
    expect(screen.getByRole('list')).toHaveTextContent(
      'The last Ed25519 key stays: the Hub’s SSH server takes only those.',
    );
  });

  it('lists a key that is in the file twice without breaking the list', async () => {
    renderSection([laptop, desktop, laptop]);

    expect(await screen.findAllByRole('button', { name: 'Remove me@laptop' })).toHaveLength(2);
    expect(screen.getByRole('button', { name: /Add an SSH key/ })).toBeInTheDocument();
  });

  it('tells keys with the same comment apart by fingerprint', async () => {
    const other = { ...desktop, comment: laptop.comment };
    renderSection([laptop, other]);

    expect(
      await screen.findByRole('button', { name: `Remove me@laptop (${laptop.fingerprint})` }),
    ).toBeEnabled();
    await userEvent.click(
      screen.getByRole('button', { name: `Remove me@laptop (${other.fingerprint})` }),
    );
    expect(
      screen.getByRole('alertdialog', { name: `Remove me@laptop (${other.fingerprint})?` }),
    ).toBeVisible();
  });

  it('keeps the last key the server takes when another Ed25519 line is refused by it', async () => {
    const refused = { ...desktop, usable: false };
    renderSection([{ ...laptop, usable: true }, refused]);

    expect(await screen.findByRole('button', { name: 'Remove me@laptop' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Remove desktop' })).toBeEnabled();
    expect(screen.getByRole('list')).toHaveTextContent(
      `${desktop.fingerprint} · not taken by the Hub’s SSH server`,
    );
  });

  it('offers no changes while sign-in is off', async () => {
    renderSection([laptop, desktop], false);

    expect(await screen.findByText(/Turn sign-in on to add or remove SSH/)).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: /Add an SSH key/ })).toBeNull();
    expect(screen.queryByRole('button', { name: /^Remove/ })).toBeNull();
  });
});

describe('the checks the page makes before asking the Hub (docs/API.md 11.8)', () => {
  it('takes one line starting with a key type the Hub takes', () => {
    expect(sshKeyProblem(`${pasted}\n`)).toBeNull();
    expect(sshKeyProblem('  ')).toBe('ssh_keys.key_required');
    expect(sshKeyProblem(`${pasted}\n${pasted}`)).toBe('ssh_keys.key_one_line');
    expect(sshKeyProblem('ssh-dss AAAA')).toBe('ssh_keys.key_type');
    expect(sshKeyProblem('no-pty ssh-ed25519 AAAA')).toBe('ssh_keys.key_type');
  });

  it('asks for an Ed25519 key first, so the first key cannot lock the Hub', () => {
    expect(sshKeyProblem('ssh-rsa AAAAB3Nza me@pc')).toBe('ssh_keys.ed25519_first');
    expect(sshKeyProblem('ecdsa-sha2-nistp256 AAAAE2Vj', [rsa])).toBe('ssh_keys.ed25519_first');
    expect(sshKeyProblem('ssh-rsa AAAAB3Nza me@pc', [laptop])).toBeNull();
    expect(sshKeyProblem(pasted, [])).toBeNull();
  });

  it('keeps the last key and the last Ed25519 key', () => {
    expect(sshKeyRemoveProblem([laptop], laptop)).toBe('ssh_keys.keep_last');
    expect(sshKeyRemoveProblem([laptop, rsa], laptop)).toBe('ssh_keys.keep_last_ed25519');
    expect(sshKeyRemoveProblem([laptop, rsa], rsa)).toBeNull();
    expect(sshKeyRemoveProblem([laptop, desktop], laptop)).toBeNull();
    expect(sshKeyRemoveProblem([laptop, { ...desktop, usable: false }], laptop)).toBe(
      'ssh_keys.keep_last_ed25519',
    );
    expect(
      sshKeyRemoveProblem([{ ...laptop, usable: false }, rsa], { ...laptop, usable: false }),
    ).toBe('ssh_keys.keep_last_ed25519');
    expect(sshKeyProblem('ssh-rsa AAAAB3Nza me@pc', [{ ...laptop, usable: false }])).toBe(
      'ssh_keys.ed25519_first',
    );
  });
});
