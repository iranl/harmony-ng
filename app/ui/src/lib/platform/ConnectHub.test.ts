import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import ConnectHub from './ConnectHub.svelte';
import { SHELL_HUB_KEY, type ShellTransport } from './shell';

function transport(overrides: Partial<ShellTransport> = {}): ShellTransport {
  return {
    fetch: vi.fn(() => Promise.resolve(new Response('{}', { status: 200 }))),
    socketFactory: vi.fn(),
    discover: vi.fn(() => Promise.resolve([])),
    platform: vi.fn(() => Promise.resolve('ios')),
    hubOverride: vi.fn(() => Promise.resolve(null)),
    credentials: {
      load: vi.fn(() => Promise.resolve(null)),
      save: vi.fn(() => Promise.resolve()),
      remove: vi.fn(() => Promise.resolve()),
    },
    deviceName: vi.fn(() => Promise.resolve('Test Mac')),
    ...overrides,
  };
}

describe('ConnectHub', () => {
  const reload = vi.fn();

  afterEach(() => {
    localStorage.clear();
    vi.unstubAllGlobals();
    reload.mockReset();
  });

  it('lists the Hubs discovery found', async () => {
    render(ConnectHub, {
      props: {
        transport: transport({
          discover: vi.fn(() =>
            Promise.resolve([
              {
                id: 'a',
                name: 'Theatre Hub',
                origin: 'http://10.0.0.245:8089',
                version: '4.0.0',
                auth: true,
              },
            ]),
          ),
        }),
      },
    });
    expect(await screen.findByText('Theatre Hub')).toBeInTheDocument();
    expect(screen.getByText('10.0.0.245:8089 · 4.0.0')).toBeInTheDocument();
  });

  it('says so where the device has no discovery', async () => {
    render(ConnectHub, {
      props: { transport: transport({ discover: vi.fn(() => Promise.reject('unsupported')) }) },
    });
    expect(await screen.findByText(/not available on this device yet/)).toBeInTheDocument();
  });

  it('checks /health, saves the Hub and reloads', async () => {
    vi.stubGlobal('location', { ...window.location, reload });
    const t = transport();
    render(ConnectHub, { props: { transport: t } });

    await userEvent.type(screen.getByLabelText('Hub address'), '10.0.0.121');
    await userEvent.click(screen.getByRole('button', { name: 'Connect' }));

    await vi.waitFor(() => expect(reload).toHaveBeenCalled());
    expect(vi.mocked(t.fetch).mock.calls[0][0]).toBe('http://10.0.0.121:8089/health');
    expect(localStorage.getItem(SHELL_HUB_KEY)).toBe('http://10.0.0.121:8089');
  });

  it('keeps the screen and explains when nothing answers', async () => {
    const t = transport({ fetch: vi.fn(() => Promise.reject(new Error('timed out'))) });
    render(ConnectHub, { props: { transport: t } });

    await userEvent.type(screen.getByLabelText('Hub address'), '10.0.0.9');
    await userEvent.click(screen.getByRole('button', { name: 'Connect' }));

    expect(await screen.findByText(/No Harmony-NG Hub answered/)).toBeInTheDocument();
    expect(localStorage.getItem(SHELL_HUB_KEY)).toBeNull();
  });
});
