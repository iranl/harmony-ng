import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { HubConnectionState } from '../../lib/services/hub.svelte';
import { HubError } from '../../lib/services/http';
import type { RfHttp } from '../../lib/services/rf';
import type { RfOtaState, RfStatusEvent } from '../../lib/services/types';
import { rfStatusFixture } from '../../test/fixtures/rfStatus';
import RfBanners from './RfBanners.svelte';

const pendingSlot2: RfStatusEvent = {
  ...rfStatusFixture,
  sync_pending: true,
  sync_pending_slot: 2,
  sync_pending_diff: 'Brightness: 2 -> 3',
};
const sending = (sent: number): RfStatusEvent => ({
  ...rfStatusFixture,
  ota: {
    ...(rfStatusFixture.ota as RfOtaState),
    in_progress: true,
    slot: 1,
    status: 1,
    sent_chunks: sent,
    total_chunks: 200,
  },
});

function setup({
  rfStatus = null as RfStatusEvent | null,
  canPush = true,
  connection = 'connected' as HubConnectionState,
  refuse = null as HubError | null,
  unsaved = false,
} = {}) {
  const hub = $state({ connection, rfStatus });
  const http = {
    get: vi.fn(),
    post: vi.fn(async () => {
      if (refuse) throw refuse;
      return { status: 'push_started' };
    }),
  };
  const snackbar = { show: vi.fn() };
  const { rerender } = render(RfBanners, {
    hub,
    canPush,
    unsaved,
    http: http as unknown as RfHttp,
    snackbar,
  });
  return { hub, http, snackbar, rerender };
}

describe('RfBanners', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('shows nothing while no remote waits and none updates', () => {
    setup({ rfStatus: rfStatusFixture });
    expect(screen.queryByRole('status')?.textContent ?? '').toBe('');
    expect(screen.queryByRole('button')).toBeNull();
  });

  it('names the slot waiting for a push, with what changed and Push for an admin', async () => {
    const { http, snackbar } = setup({ rfStatus: pendingSlot2 });

    expect(
      await screen.findByText('Remote settings changed for slot 2: push them to the remote.'),
    ).toBeTruthy();
    expect(screen.getByText('Brightness: 2 -> 3')).toBeTruthy();
    await userEvent.click(screen.getByRole('button', { name: 'Push to remote' }));
    expect(http.post).toHaveBeenCalledWith('/api/rf/push-config');
    expect(snackbar.show).toHaveBeenCalledWith('Settings sent to the remotes.');
  });

  it('says what a push will send, when the Hub lists it', async () => {
    const { hub } = setup({
      rfStatus: {
        ...pendingSlot2,
        sync_pending_changes: [
          { kind: 'device', action: 'changed', id: '1', name: '<i>TV</i> {count}' },
          { kind: 'remote_settings', action: 'changed', slot: 2, fields: ['brightness'] },
        ],
        sync_pending_changes_omitted: 0,
      },
    });

    // Nothing is left out: no details, and not the English text of the Hub either.
    expect(
      await screen.findByText('To send: <i>TV</i> {count} changed · Brightness (Slot 2)'),
    ).toBeTruthy();
    expect(screen.queryByText('Pending changes')).toBeNull();
    expect(screen.queryByText('Brightness: 2 -> 3')).toBeNull();

    hub.rfStatus = { ...hub.rfStatus!, sync_pending_changes_omitted: 1 };
    expect(await screen.findByText('Pending changes')).toBeTruthy();
    expect(screen.getAllByRole('listitem').map((item) => item.textContent)).toEqual([
      '<i>TV</i> {count} changed',
      'Brightness (Slot 2)',
      '1 more change',
    ]);
  });

  it('gives a user the condition without the button', async () => {
    setup({ rfStatus: { ...pendingSlot2, sync_pending_slot: 0 }, canPush: false });

    expect(
      await screen.findByText('Remote settings changed: push them to the remotes.'),
    ).toBeTruthy();
    expect(screen.queryByRole('button', { name: 'Push to remote' })).toBeNull();
  });

  it('keeps Push from a page with unsaved changes, which the push would leave out', async () => {
    const { rerender } = setup({ rfStatus: pendingSlot2, unsaved: true });

    expect(await screen.findByText('Save the changes on this page first.')).toBeTruthy();
    expect(screen.queryByRole('button', { name: 'Push to remote' })).toBeNull();

    await rerender({ unsaved: false });
    expect(await screen.findByRole('button', { name: 'Push to remote' })).toBeTruthy();
    expect(screen.queryByText('Save the changes on this page first.')).toBeNull();
  });

  it('asks a user, who cannot push, for no save either', async () => {
    setup({ rfStatus: pendingSlot2, canPush: false, unsaved: true });

    expect(
      await screen.findByText('Remote settings changed for slot 2: push them to the remote.'),
    ).toBeTruthy();
    expect(screen.queryByText('Save the changes on this page first.')).toBeNull();
  });

  it('shows the Hub refusing the push', async () => {
    const refuse = new HubError('http', 'RF OTA in progress', { status: 409 });
    const { snackbar } = setup({ rfStatus: pendingSlot2, refuse });

    await userEvent.click(await screen.findByRole('button', { name: 'Push to remote' }));
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith('The action failed: RF OTA in progress', {
        duration: 8000,
      }),
    );
  });

  it('follows an RF update from the events, over every screen', async () => {
    const { hub } = setup({ rfStatus: sending(50) });

    expect(
      await screen.findByText('Updating the remote in slot 1: 25%. Keep it near the Hub.'),
    ).toBeTruthy();
    const meter = screen.getByRole('progressbar', { name: 'Update of slot 1' });
    expect(meter).toHaveAttribute('aria-valuemax', '200');

    hub.rfStatus = sending(150);
    expect(
      await screen.findByText('Updating the remote in slot 1: 75%. Keep it near the Hub.'),
    ).toBeTruthy();

    hub.rfStatus = rfStatusFixture;
    await waitFor(() => expect(screen.queryByRole('progressbar')).toBeNull());
  });

  it('hides the push while an update runs, and both while the Hub is out of reach', async () => {
    const { hub } = setup({ rfStatus: { ...sending(10), sync_pending: true } });

    await screen.findByRole('progressbar');
    expect(screen.queryByRole('button', { name: 'Push to remote' })).toBeNull();

    hub.connection = 'unreachable';
    await waitFor(() => expect(screen.queryByRole('progressbar')).toBeNull());
  });
});
