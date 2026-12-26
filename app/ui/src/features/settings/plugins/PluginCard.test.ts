import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { runningPlugin } from '../../../test/fixtures/plugins';
import { mockHubHttp } from '../../../test/mock-hub-http';
import PluginCard from './PluginCard.svelte';

afterEach(() => appSnackbar().clear());

describe('PluginCard', () => {
  it('is usable again when reading the list back fails after an action', async () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => ({ ok: true }),
    );
    const onchanged = vi.fn(async () => {
      throw new Error('list unreadable');
    });
    render(PluginCard, { http, plugin: runningPlugin, canInstall: true, onchanged });

    await userEvent.click(screen.getByRole('button', { name: 'Restart Demo TV' }));

    await waitFor(() => expect(onchanged).toHaveBeenCalled());
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'Restart Demo TV' })).toBeEnabled(),
    );
  });

  it('shows a Setup link only when the plugin declares manifest.setup', () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => ({ ok: true }),
    );
    const onchanged = vi.fn(async () => {});
    const { unmount } = render(PluginCard, {
      http,
      plugin: runningPlugin,
      canInstall: true,
      onchanged,
    });
    expect(screen.queryByRole('link', { name: 'Setup' })).not.toBeInTheDocument();
    unmount();

    render(PluginCard, {
      http,
      plugin: {
        ...runningPlugin,
        manifest: {
          ...runningPlugin.manifest,
          setup: { schema: { sections: [] } },
        },
      },
      canInstall: true,
      onchanged,
    });
    expect(screen.getByRole('link', { name: 'Setup' })).toHaveAttribute(
      'href',
      `/settings/plugins/${encodeURIComponent(runningPlugin.id)}/setup`,
    );
  });
});
