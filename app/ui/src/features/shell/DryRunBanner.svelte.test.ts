import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { HubConnectionState } from '../../lib/services/hub.svelte';
import { HubError } from '../../lib/services/http';
import type { ConfigChangedEvent, ConfigFileName, HubSettings } from '../../lib/services/types';
import { hubSettingsFixture } from '../../test/fixtures/settings';
import { DryRunState, type DryRunHttp } from './dry-run.svelte';
import DryRunBanner from './DryRunBanner.svelte';

const message = 'Dry run on: nothing goes out over infrared, Bluetooth or MQTT.';
const settings = (dryRun: boolean): HubSettings => ({ ...hubSettingsFixture, dry_run: dryRun });

function setup({
  dryRun = true,
  canTurnOff = true,
  connection = 'connected' as HubConnectionState,
} = {}) {
  const hub = $state({
    connection,
    configChanged: null as ConfigChangedEvent | null,
    resyncCount: 0,
  });
  const http = {
    get: vi.fn(async () => settings(dryRun)),
    post: vi.fn(async (_path: string, body: { dry_run: boolean }) => settings(body.dry_run)),
  };
  const onturnedoff = vi.fn();
  render(DryRunBanner, {
    hub,
    dryRun: new DryRunState(http as unknown as DryRunHttp),
    canTurnOff,
    onturnedoff,
  });
  const changed = (files: ConfigFileName[]) =>
    (hub.configChanged = { type: 'config_changed', seq: 1, ts: 1, files });
  return { hub, http, onturnedoff, changed };
}

describe('DryRunBanner', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('warns while the Hub is in dry run, with Turn off for an admin', async () => {
    setup();

    expect(await screen.findByText(message)).toBeTruthy();
    expect(screen.getByText(message).closest('.banner')).toHaveAttribute('data-tone', 'warning');
    expect(screen.getByRole('button', { name: 'Turn off' })).toBeTruthy();
  });

  it('shows nothing while the Hub sends for real', async () => {
    const { http } = setup({ dryRun: false });

    await waitFor(() => expect(http.get).toHaveBeenCalledOnce());
    await tick();
    expect(document.querySelector('.banner')).toBeNull();
  });

  it('has no Turn off for the user role', async () => {
    setup({ canTurnOff: false });

    expect(await screen.findByText(message)).toBeTruthy();
    expect(screen.queryByRole('button')).toBeNull();
  });

  it('reads once the Hub connects and hides while it is out of reach', async () => {
    const { hub, http } = setup({ connection: 'connecting' });
    await tick();
    expect(http.get).not.toHaveBeenCalled();

    hub.connection = 'connected';
    expect(await screen.findByText(message)).toBeTruthy();

    hub.connection = 'unreachable';
    await tick();
    expect(screen.queryByText(message)).toBeNull();
  });

  it('reads again when the settings change or after a resync, not for other files', async () => {
    const { hub, http, changed } = setup();
    await waitFor(() => expect(http.get).toHaveBeenCalledTimes(1));

    changed(['devices']);
    await tick();
    expect(http.get).toHaveBeenCalledTimes(1);

    http.get.mockResolvedValueOnce(settings(false));
    changed(['devices', 'settings']);
    await waitFor(() => expect(screen.queryByText(message)).toBeNull());

    hub.resyncCount += 1;
    expect(await screen.findByText(message)).toBeTruthy();
    expect(http.get).toHaveBeenCalledTimes(3);
  });

  it('turns it off, then the banner goes', async () => {
    const { http, onturnedoff } = setup();

    await userEvent.click(await screen.findByRole('button', { name: 'Turn off' }));

    await waitFor(() => expect(screen.queryByText(message)).toBeNull());
    expect(http.post).toHaveBeenCalledExactlyOnceWith('/api/settings', { dry_run: false });
    expect(onturnedoff).toHaveBeenCalledOnce();
  });

  it('says so when it could not turn it off', async () => {
    const { http, onturnedoff } = setup();
    http.post.mockRejectedValueOnce(new HubError('network', 'Failed to fetch'));

    await userEvent.click(await screen.findByRole('button', { name: 'Turn off' }));

    expect(
      await screen.findByText('Dry run is still on: the Hub could not turn it off. Try again.'),
    ).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Turn off' })).toBeTruthy();
    expect(onturnedoff).not.toHaveBeenCalled();
  });
});
