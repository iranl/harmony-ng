import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import type { HubSettings } from '../../../lib/services/types';
import { hubSettingsFixture } from '../../../test/fixtures/settings';
import { mockHubHttp } from '../../../test/mock-hub-http';
import SourceSection from './SourceSection.svelte';

/** A Hub that stores what it is sent, as `POST /api/settings` answers it. */
function setup(stored: HubSettings = { ...hubSettingsFixture }) {
  const http = mockHubHttp(
    async (): Promise<unknown> => ({ ...stored }),
    async (_path: string, body: Partial<HubSettings>): Promise<unknown> => {
      Object.assign(stored, body);
      return { ...stored };
    },
  );
  const pending = vi.fn();
  render(SourceSection, {
    props: {
      http,
      get pending() {
        return false;
      },
      set pending(value: boolean) {
        pending(value);
      },
    },
    context: routerContext(createRouter()),
  });
  return { http, stored, pending };
}

const saveSource = () => screen.getByRole('button', { name: 'Save the source' });

afterEach(() => appSnackbar().clear());

describe('SourceSection', () => {
  it('saves a mirror as the Hub reads it, and refuses an address it would not take', async () => {
    const { http, pending } = setup();
    const source = await screen.findByRole('textbox', { name: 'Address' });
    expect(saveSource()).toBeDisabled();
    await userEvent.type(source, 'ftp://mirror.example.net');
    expect(
      screen.getByText('Enter an http:// or https:// address without spaces or quotes.'),
    ).toBeInTheDocument();
    expect(saveSource()).toBeDisabled();
    // Check and Install use the stored source: the screen holds them until it is saved.
    expect(pending).toHaveBeenLastCalledWith(true);
    expect(screen.getByText(/Save the new update source/)).toBeInTheDocument();

    await userEvent.clear(source);
    await userEvent.type(source, ' https://mirror.example.net/ota/bin/mips/ ');
    await userEvent.click(saveSource());
    expect(http.post).toHaveBeenCalledWith('/api/settings', {
      update_repo: 'https://mirror.example.net/ota',
    });
    await waitFor(() => expect(source).toHaveValue('https://mirror.example.net/ota'));
    expect(saveSource()).toBeDisabled();
    expect(pending).toHaveBeenLastCalledWith(false);
  });

  it('opens unchanged on a Hub that stores the default source by its address', async () => {
    setup({ ...hubSettingsFixture, update_repo: hubSettingsFixture.update_repo_default });
    expect(await screen.findByRole('textbox', { name: 'Address' })).toHaveValue('');
    expect(saveSource()).toBeDisabled();
  });

  it('turns the Hub’s own daily update check off at once, on a Hub that has it', async () => {
    const { http, stored } = setup({ ...hubSettingsFixture, auto_update_check: true });
    const daily = await screen.findByRole('switch', { name: /Check for updates every day/ });
    expect(daily).toBeChecked();
    expect(screen.getByText(/sends nothing about itself/)).toBeInTheDocument();
    await userEvent.click(daily);
    expect(http.post).toHaveBeenCalledWith('/api/settings', { auto_update_check: false });
    await waitFor(() => expect(stored.auto_update_check).toBe(false));
    expect(daily).not.toBeChecked();
  });

  it('puts the switch back when the Hub refuses the change', async () => {
    const { http } = setup({ ...hubSettingsFixture, auto_update_check: true });
    const daily = await screen.findByRole('switch', { name: /Check for updates every day/ });
    http.post.mockRejectedValueOnce(new Error('Hub busy'));
    await userEvent.click(daily);
    await waitFor(() => expect(daily).toBeChecked());
    expect(appSnackbar().current?.message).toMatch(/Hub busy/);
  });

  it('shows no daily check switch on a Hub too old to have it', async () => {
    setup();
    await screen.findByRole('textbox', { name: 'Address' });
    expect(screen.queryByRole('switch', { name: /Check for updates every day/ })).toBeNull();
  });
});
