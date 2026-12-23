import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import type { OidcConfig } from '../../../lib/services/types';
import { reply, scriptedHub, sent } from '../../../test/scripted-hub';
import OidcSection from './OidcSection.svelte';

const stored: OidcConfig = {
  ok: true,
  enabled: true,
  usable: true,
  auth_enabled: true,
  issuer: 'https://id.example/realms/home',
  client_id: 'harmony-hub',
  has_client_secret: true,
  redirect_uri: 'http://hub.test/api/auth/oidc/callback',
  scopes: 'profile',
  username_claim: 'preferred_username',
  role_claim: 'groups',
  admin_values: ['hub-admins'],
  user_values: ['hub-users', 'family'],
  label: 'Keycloak',
  redirect_uri_hint: 'http://hub.test/api/auth/oidc/callback',
};

function renderSection(
  config: OidcConfig | Response,
  authEnabled = true,
  save: unknown = { ok: true },
) {
  const { http, fetch } = scriptedHub({
    'GET /api/auth/oidc/config': config,
    'POST /api/auth/oidc/config': save,
  });
  render(OidcSection, { http, authEnabled });
  return fetch;
}

describe('OidcSection', () => {
  it('says how the login is offered', async () => {
    renderSection(stored);

    expect(await screen.findByText('Offered as “Keycloak”')).toBeInTheDocument();
  });

  it('says single sign-on needs sign-in while it is off', async () => {
    renderSection({ ...stored, auth_enabled: false }, false);

    expect(
      await screen.findByText(
        'Turn on authentication first: single sign-on is offered only while it is on.',
      ),
    ).toBeInTheDocument();
  });

  it('saves the form, the lists split at commas, and keeps the stored secret when left empty', async () => {
    const fetch = renderSection(stored);

    await userEvent.click(await screen.findByRole('button', { name: 'Change Identity provider' }));
    const sheet = screen.getByRole('dialog', { name: 'Single sign-on (OpenID Connect)' });
    const admins = within(sheet).getByLabelText('Values for admin (comma separated)');
    await userEvent.clear(admins);
    await userEvent.type(admins, 'hub-admins , ops,');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Save' }));

    const save = sent(fetch).find((request) => request.request === 'POST /api/auth/oidc/config');
    expect(save?.body).toEqual({
      enabled: true,
      issuer: 'https://id.example/realms/home',
      client_id: 'harmony-hub',
      redirect_uri: 'http://hub.test/api/auth/oidc/callback',
      scopes: 'profile',
      username_claim: 'preferred_username',
      role_claim: 'groups',
      admin_values: ['hub-admins', 'ops'],
      user_values: ['hub-users', 'family'],
      label: 'Keycloak',
    });
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('sends a new secret once typed', async () => {
    const fetch = renderSection(stored);

    await userEvent.click(await screen.findByRole('button', { name: 'Change Identity provider' }));
    const sheet = screen.getByRole('dialog');
    await userEvent.type(
      within(sheet).getByLabelText('Client secret (confidential clients only)', { exact: true }),
      'n3w',
    );
    await userEvent.click(within(sheet).getByRole('button', { name: 'Save' }));

    const save = sent(fetch).find((request) => request.request === 'POST /api/auth/oidc/config');
    expect((save?.body as { client_secret?: string }).client_secret).toBe('n3w');
  });

  it("keeps the form open with the Hub's reason when it refuses", async () => {
    renderSection(stored, true, reply(400, { ok: false, error: 'issuer must be an https:// URL' }));

    await userEvent.click(await screen.findByRole('button', { name: 'Change Identity provider' }));
    const sheet = screen.getByRole('dialog');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Save' }));

    expect(await within(sheet).findByText(/issuer must be an https:\/\/ URL/)).toBeInTheDocument();
  });

  it('shows nothing for a Hub without single sign-on', async () => {
    renderSection(reply(404, { ok: false, error: 'Not Found' }));

    await vi.waitFor(() =>
      expect(screen.queryByText('Single sign-on (OpenID Connect)')).toBeNull(),
    );
    expect(screen.queryByRole('alert')).toBeNull();
  });

  it('offers a retry when the settings cannot be read', async () => {
    renderSection(reply(500, { ok: false, error: 'busy' }));

    expect(
      await screen.findByText('The single sign-on settings could not be loaded.'),
    ).toBeInTheDocument();
  });
});
