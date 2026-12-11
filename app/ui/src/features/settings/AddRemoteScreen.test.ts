import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import type { BtStatus } from '../../lib/services/types';
import AddRemoteScreen from './AddRemoteScreen.svelte';
import { POLL_MS, type AddRemoteApi } from './add-remote';

const REMOTE = '00:66:77:88:99:AA';
const PS3 = {
  addr: '00:11:22:33:44:55',
  name: 'Sony PS3',
  connected: true,
  paired: true,
  profile: 'ps3',
};

function status(bd?: BtStatus['bd_remote']): BtStatus {
  return { ok: true, running: true, connected: true, pairing: false, hosts: [PS3], bd_remote: bd };
}

function fakeApi(): AddRemoteApi & { bt: BtStatus } {
  const api = {
    bt: status(),
    btStatus: vi.fn(async () => api.bt),
    rfStatus: vi.fn(async () => ({ ok: true, running: true, pairing_active: false, slots: [] })),
    bleStatus: vi.fn(async () => ({})),
    startHarmony: vi.fn(async () => {}),
    stopHarmony: vi.fn(async () => {}),
    startBleScan: vi.fn(async () => {}),
    pairBle: vi.fn(async () => {}),
    startBd: vi.fn(async () => {
      api.bt = status({ addr: '', connected: false, pairing: true });
    }),
    forgetBd: vi.fn(async () => {
      api.bt = status();
    }),
  };
  return api;
}

describe('AddRemoteScreen, BD Remote', () => {
  let clock = 0;

  beforeEach(() => {
    vi.useFakeTimers({ shouldAdvanceTime: true });
    clock = 1_000_000;
  });

  afterEach(() => vi.useRealTimers());

  async function advance(ms: number): Promise<void> {
    clock += ms;
    await vi.advanceTimersByTimeAsync(ms);
  }

  it('registers a remote held in pairing mode', async () => {
    const api = fakeApi();
    const user = userEvent.setup({ advanceTimers: vi.advanceTimersByTime });
    render(AddRemoteScreen, { api, clock: () => clock });

    await user.click(screen.getByRole('radio', { name: /PlayStation 3 BD Remote/ }));
    await user.click(await screen.findByRole('button', { name: 'Search' }));

    expect(api.startBd).toHaveBeenCalledOnce();
    expect(
      await screen.findByText('Looking for a BD Remote in pairing mode…', { selector: 'p' }),
    ).toBeTruthy();

    api.bt = status({ addr: REMOTE, connected: true, pairing: false });
    await advance(POLL_MS * 3);

    expect(
      await screen.findByText(`Registered ${REMOTE}. Its keys now go to the PS3.`),
    ).toBeTruthy();
    expect(screen.getByText(`Registered remote: ${REMOTE}`)).toBeTruthy();

    await user.click(screen.getByRole('button', { name: 'Forget remote' }));
    expect(api.forgetBd).toHaveBeenCalledOnce();
  });

  it('warns when the Hub has no PS3 host', async () => {
    const api = fakeApi();
    api.bt = { ...status(), hosts: [] };
    const user = userEvent.setup({ advanceTimers: vi.advanceTimersByTime });
    render(AddRemoteScreen, { api, clock: () => clock });

    await user.click(screen.getByRole('radio', { name: /PlayStation 3 BD Remote/ }));

    expect(await screen.findByText(/Register the Hub with your PS3 first/)).toBeTruthy();
  });
});
