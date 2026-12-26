import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';
import { HubError } from '../../../lib/services/http';
import type { UsbBootStatus } from '../../../lib/services/types';
import { mockHubHttp } from '../../../test/mock-hub-http';
import UsbBootSection from './UsbBootSection.svelte';

const onStick: UsbBootStatus = {
  ok: true,
  running: 'main',
  systems: [
    { name: 'main', size_kb: 9760 },
    { name: 'test', size_kb: 9700 },
  ],
  default: 'main',
};

function renderSection(status: UsbBootStatus | Error, reply?: (body: unknown) => UsbBootStatus) {
  const http = mockHubHttp(
    async (): Promise<unknown> => {
      if (status instanceof Error) throw status;
      return status;
    },
    async (_path: string, body: unknown): Promise<unknown> => reply?.(body) ?? status,
  );
  const view = render(UsbBootSection, { http });
  return { http, view };
}

describe('UsbBootSection', () => {
  it('shows nothing on a flash boot or on a Hub without the route', async () => {
    const { http, view } = renderSection({ ...onStick, running: '', systems: [], default: '' });
    await waitFor(() => expect(http.get).toHaveBeenCalledWith('/api/usb-boot'));
    expect(view.container.textContent?.trim()).toBe('');

    const missing = renderSection(new HubError('http', 'Not found', { status: 404 }));
    await waitFor(() => expect(missing.http.get).toHaveBeenCalled());
    expect(missing.view.container.textContent?.trim()).toBe('');
  });

  it('picks the system that boots next, or the flash', async () => {
    const { http } = renderSection(onStick, (body) =>
      (body as { action: string }).action === 'off'
        ? { ...onStick, default: '' }
        : { ...onStick, default: 'test' },
    );
    expect(await screen.findByText('Running from the USB stick: main')).toBeTruthy();
    expect(screen.getByText('Boots next')).toBeTruthy();

    await userEvent.click(screen.getByRole('button', { name: 'Boot next' }));
    expect(http.post).toHaveBeenCalledWith('/api/usb-boot', { action: 'default', system: 'test' });
    await waitFor(() =>
      expect(screen.getAllByRole('button', { name: 'Boot next' })).toHaveLength(1),
    );

    await userEvent.click(screen.getByRole('button', { name: 'Use the flash' }));
    expect(http.post).toHaveBeenCalledWith('/api/usb-boot', { action: 'off' });
    await waitFor(() => expect(screen.queryByRole('button', { name: 'Use the flash' })).toBeNull());
  });

  it('says why the Hub refused', async () => {
    const http = mockHubHttp(
      async (): Promise<unknown> => onStick,
      async (): Promise<unknown> => {
        throw new HubError('http', 'No such system on the stick', { status: 400 });
      },
    );
    render(UsbBootSection, { http });
    await userEvent.click(await screen.findByRole('button', { name: 'Boot next' }));
    expect((await screen.findByRole('alert')).textContent).toContain('No such system on the stick');
  });
});
