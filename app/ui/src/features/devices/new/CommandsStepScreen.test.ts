import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { createRouter } from '../../../lib/router/router.svelte';
import type { Device } from '../../../lib/services/types';
import CommandsStepHost from '../../../test/harness/CommandsStepHost.svelte';
import { devicesTab } from '../../../test/harness/devices-tab.svelte';

const tv: Device = { id: '7', name: 'Living TV', type: 'IR', commands: [] };

function open(start = 'type', id = '7', device = tv) {
  window.history.replaceState(null, '', `#/devices/new/${start}/commands/${id}`);
  const router = createRouter();
  const navigate = vi.spyOn(router, 'navigate').mockResolvedValue();
  const tab = devicesTab([device]);
  render(CommandsStepHost, { router, params: { start, id }, inventory: tab.inventory });
  return { ...tab, navigate };
}

const steps = async () =>
  within(await screen.findByRole('navigation', { name: 'Wizard steps' })).getAllByRole('button');

afterEach(() => {
  vi.restoreAllMocks();
  window.history.replaceState(null, '', '#/');
});

describe('CommandsStepScreen', () => {
  it('is the last step, the ones that made the device closed', async () => {
    open();
    const [type, details, icon, commands] = await steps();
    expect(screen.getByText('Step 4 of 4')).toBeInTheDocument();
    expect(commands).toHaveAttribute('aria-current', 'step');
    for (const step of [type, details, icon]) expect(step).toBeDisabled();
    expect(screen.getByText(/^Living TV is created\./)).toBeInTheDocument();
  });

  it('has a title of its own, which the shell gives the focus', async () => {
    open();
    expect(await screen.findByRole('heading', { name: 'Add to Living TV' })).toBeInTheDocument();
  });

  it.each<[string, Device]>([
    ['has commands', { ...tv, commands: [{ name: 'Mute' }] }],
    ['takes none here', { ...tv, type: 'HomeAssistant' }],
  ])('goes to the Commands tab for a device that %s', async (_, device) => {
    const { navigate } = open('type', '7', device);
    await vi.waitFor(() =>
      expect(navigate.mock.calls).toEqual([['/devices/7/commands', { replace: true }]]),
    );
  });

  it('stays open when a command is added from elsewhere', async () => {
    const { navigate, inventory, inventoryHttp } = open();
    await steps();
    inventoryHttp.get.mockResolvedValue({ devices: [{ ...tv, commands: [{ name: 'Mute' }] }] });
    await inventory.load();
    await vi.waitFor(() => expect(inventory.device('7')?.commands).toHaveLength(1));
    expect(navigate).not.toHaveBeenCalled();
  });

  it('names the steps of a template', async () => {
    open('template');
    expect((await steps()).map((step) => step.textContent)).toEqual([
      'Type',
      'Template',
      'Setup',
      'Commands',
    ]);
  });

  it('opens a creator over the Commands tab, which takes the wizard’s place', async () => {
    const { navigate } = open();
    await userEvent.click(await screen.findByRole('button', { name: /^Paste a code/ }));
    expect(navigate.mock.calls).toEqual([
      ['/devices/7/commands', { replace: true }],
      ['/devices/7/commands/add/ir/paste'],
    ]);
  });

  it('leaves for the Commands tab on Later', async () => {
    const { navigate } = open();
    await userEvent.click(await screen.findByRole('button', { name: 'Later' }));
    expect(navigate.mock.calls).toEqual([['/devices/7/commands', { replace: true }]]);
  });

  it('says so for a device the Hub does not have', async () => {
    open('type', 'gone');
    expect(await screen.findByText('This device is not on the Hub.')).toBeInTheDocument();
  });
});
