import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { HubError } from '../../../lib/services/http';
import type { UsbStorageStatus } from '../../../lib/services/types';
import { mockHubHttp } from '../../../test/mock-hub-http';
import UsbStorageSection from './UsbStorageSection.svelte';

const flash: UsbStorageStatus = { ok: true, mode: 'flash', disks: [], busy: false, message: '' };

const unreachable = () => new HubError('network', 'Hub unreachable');

/** `GET /api/usb-storage` answers each status in turn, then keeps the last one. */
function renderSection(...statuses: (UsbStorageStatus | Error | Promise<UsbStorageStatus>)[]) {
  let read = 0;
  const http = mockHubHttp(
    async (): Promise<unknown> => {
      const status = statuses[Math.min(read++, statuses.length - 1)];
      if (status instanceof Error) throw status;
      return await status;
    },
    async (): Promise<unknown> => ({ ok: true, status: 'running' }),
  );
  const update = { askInstall: vi.fn(), following: false };
  render(UsbStorageSection, { http, update, pollMs: 10 });
  return { http, update };
}

const dataRow = () => screen.findByText('Data, icons and plugins');

describe('UsbStorageSection', () => {
  it('scans for sticks after saying the USB port changes mode', async () => {
    const { http } = renderSection(flash, {
      ...flash,
      disks: [{ device: '/dev/sda', size_kb: 7800000 }],
    });
    await dataRow();
    expect(screen.getByText("On the Hub's flash")).toBeTruthy();
    expect(screen.getByText(/shows here after a scan/)).toBeTruthy();

    await userEvent.click(screen.getByRole('button', { name: 'Scan' }));
    const dialog = screen.getByRole('dialog', { name: 'Look for USB sticks?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Scan' }));

    expect(http.post).toHaveBeenCalledWith('/api/usb-storage', { action: 'scan' });
    expect(await screen.findByText('/dev/sda')).toBeTruthy();
    expect(screen.getByText('7,617.2 MB')).toBeTruthy();
  });

  it('erases a stick only after a destructive confirmation, then follows the set-up', async () => {
    const disk = { device: '/dev/sda', size_kb: 7800000 };
    const { http } = renderSection(
      { ...flash, disks: [disk] },
      { ...flash, disks: [disk], busy: true },
      // The set-up stops the Hub's services and reboots it: reads go unanswered for a while.
      unreachable(),
      unreachable(),
      { ...flash, mode: 'usb', device: '/dev/sda1', total_kb: 7800000, free_kb: 7700000 },
    );

    await userEvent.click(await screen.findByRole('button', { name: 'Set up' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Erase /dev/sda (7,617.2 MB)?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(http.post).not.toHaveBeenCalled();

    await userEvent.click(screen.getByRole('button', { name: 'Set up' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Set up' }),
    );

    expect(http.post).toHaveBeenCalledWith('/api/usb-storage', {
      action: 'setup',
      device: '/dev/sda',
      confirm: true,
    });
    expect(
      await screen.findByText('On the USB stick /dev/sda1: 7,519.5 MB free of 7,617.2 MB'),
    ).toBeTruthy();
    expect(http.get).toHaveBeenCalledTimes(5);
    expect(screen.queryByRole('alert')).toBeNull();
  });

  it('drops a read answered after a newer one', async () => {
    const usb: UsbStorageStatus = { ...flash, mode: 'usb', device: '/dev/sda1' };
    let answerLate: () => void = () => undefined;
    const late = new Promise<UsbStorageStatus>((resolve) => (answerLate = () => resolve(usb)));
    const { http } = renderSection(usb, unreachable(), late, flash);
    const goBack = async () => {
      await userEvent.click(await screen.findByRole('button', { name: 'Use the flash' }));
      await userEvent.click(
        within(screen.getByRole('dialog')).getByRole('button', { name: 'Use the flash' }),
      );
    };

    // The read after the first action goes unanswered; the one after it hangs.
    await goBack();
    await waitFor(() => expect(http.get).toHaveBeenCalledTimes(3));
    await goBack();
    expect(await screen.findByText("On the Hub's flash")).toBeTruthy();

    answerLate();
    await new Promise((resolve) => setTimeout(resolve, 30));
    expect(screen.getByText("On the Hub's flash")).toBeTruthy();
  });

  it('goes back to the flash from a stick, and from a stick missing at start', async () => {
    const { http } = renderSection({ ...flash, mode: 'usb-missing' });
    expect(await screen.findByText(/missing at start: the Hub runs in rescue mode/)).toBeTruthy();

    await userEvent.click(screen.getByRole('button', { name: 'Use the flash' }));
    await userEvent.click(
      within(screen.getByRole('dialog', { name: 'Go back to the flash?' })).getByRole('button', {
        name: 'Use the flash',
      }),
    );

    expect(http.post).toHaveBeenCalledWith('/api/usb-storage', { action: 'disable' });
  });

  it('waits while an action runs, through a Hub restart, then says how it ended', async () => {
    renderSection({ ...flash, busy: true }, unreachable(), {
      ...flash,
      failed: true,
      message: 'mke2fs failed',
      package: 'missing',
    });

    expect(await screen.findByText('An action is running on the Hub…')).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Scan' })).toBeDisabled();
    expect(await screen.findByText('Last try failed: mke2fs failed')).toBeTruthy();
    expect(screen.getByText('The USB storage drivers are downloaded first.')).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Scan' })).toBeEnabled();
  });

  it('offers the update that brings the drivers', async () => {
    const { update } = renderSection({ ...flash, update_required: true });

    await userEvent.click(await screen.findByRole('button', { name: 'Update the Hub' }));

    expect(update.askInstall).toHaveBeenCalled();
  });

  it('says why the Hub refused an action', async () => {
    const { http } = renderSection({ ...flash, mode: 'usb', device: '/dev/sda1' });
    http.post.mockRejectedValueOnce(new HubError('http', 'action running', { status: 409 }));

    await userEvent.click(await screen.findByRole('button', { name: 'Use the flash' }));
    await userEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Use the flash' }),
    );

    expect((await screen.findByRole('alert')).textContent).toBe('The Hub refused: action running');
  });

  it('says a read failed and keeps the section, unless the Hub has no such route', async () => {
    renderSection(new HubError('http', 'Internal error', { status: 500 }));

    expect((await screen.findByRole('alert')).textContent).toBe(
      'Could not read the USB storage: Internal error',
    );
    expect(screen.getByText('USB storage')).toBeTruthy();
  });

  it('says a read the Hub refused after an action, without reading again', async () => {
    const usb: UsbStorageStatus = { ...flash, mode: 'usb', device: '/dev/sda1' };
    const { http } = renderSection(usb, new HubError('http', 'Internal error', { status: 500 }));

    await userEvent.click(await screen.findByRole('button', { name: 'Use the flash' }));
    await userEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Use the flash' }),
    );

    expect((await screen.findByRole('alert')).textContent).toBe(
      'Could not read the USB storage: Internal error',
    );
    await new Promise((resolve) => setTimeout(resolve, 30));
    expect(http.get).toHaveBeenCalledTimes(2);
  });

  it('gives up on an unanswered read when no action runs', async () => {
    renderSection(unreachable());

    expect((await screen.findByRole('alert')).textContent).toBe(
      'Could not read the USB storage: Hub unreachable',
    );
  });

  it('shows nothing on a Hub without USB storage', async () => {
    const { http } = renderSection(new HubError('http', 'Not found', { status: 404 }));

    await waitFor(() => expect(http.get).toHaveBeenCalled());
    expect(screen.queryByText('USB storage')).toBeNull();
  });
});
