import { fireEvent, render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import type { HubHttpClient } from '../../../lib/services/http';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import { devicesTab } from '../../../test/harness/devices-tab.svelte';
import { CommandRun } from './command-run.svelte';
import IrLabScreen from './IrLabScreen.svelte';

function renderLab() {
  const tab = devicesTab();
  const run = new CommandRun(tab.http as unknown as HubHttpClient);
  const view = render(IrLabScreen, { inventory: tab.inventory, hub: tab.hub, run });
  return { ...tab, run, ...view };
}

const sent = (http: ReturnType<typeof devicesTab>['http']) =>
  (http.post.mock.calls as unknown as [string, { deviceId: string; command: string }][]).map(
    ([, body]) => `${body.deviceId}:${body.command}`,
  );

const checklist = () => screen.getByRole('group', { name: 'Commands to send' });
const ticked = () =>
  within(checklist())
    .getAllByRole('checkbox')
    .filter((box) => (box as HTMLInputElement).checked)
    .map((box) => box.parentElement?.textContent?.trim());

describe('IrLabScreen', () => {
  afterEach(() => {
    vi.useRealTimers();
  });

  it('ticks every command of the first device, and sends the ones left ticked in order', async () => {
    const { http } = renderLab();
    await screen.findByRole('combobox', { name: 'Device' });
    const boxes = within(checklist()).getAllByRole('checkbox');
    expect(boxes.map((box) => (box as HTMLInputElement).checked)).toEqual([true, true, true]);

    await userEvent.click(within(checklist()).getByRole('checkbox', { name: 'PowerOff' }));
    await userEvent.clear(screen.getByRole('spinbutton', { name: 'Gap between commands (ms)' }));
    await userEvent.type(
      screen.getByRole('spinbutton', { name: 'Gap between commands (ms)' }),
      '0',
    );
    await userEvent.click(screen.getByRole('button', { name: 'Send 2 commands' }));

    await waitFor(() => expect(sent(http)).toEqual(['2001:PowerOn', '2001:Input HDMI 1']));
    expect(await screen.findByText('Finished: all 2 commands')).toBeTruthy();
    expect(screen.getByRole('progressbar', { name: 'Commands sent' })).toBeTruthy();
  });

  it('lists the commands of the device chosen, a hidden one included', async () => {
    renderLab();

    await userEvent.selectOptions(
      await screen.findByRole('combobox', { name: 'Device' }),
      'Projector',
    );

    expect(
      within(checklist())
        .getAllByRole('checkbox')
        .map((box) => box.parentElement?.textContent?.trim()),
    ).toEqual(['PowerToggle']);
  });

  it('keeps the ticks when the device is read again, reordered by another client', async () => {
    const { inventory, inventoryHttp } = renderLab();
    await screen.findByRole('combobox', { name: 'Device' });
    await userEvent.click(within(checklist()).getByRole('checkbox', { name: 'PowerOff' }));

    const [tv, ...others] = inventoryFixture.devices;
    const reordered = { ...tv, commands: [...tv.commands].reverse().slice(0, 2) };
    inventoryHttp.get.mockResolvedValueOnce({ devices: [reordered, ...others] });
    await inventory.load();

    await waitFor(() => expect(ticked()).toEqual(['Input HDMI 1']));
    expect(within(checklist()).getAllByRole('checkbox')).toHaveLength(2);
  });

  it('ticks every command of the next device chosen', async () => {
    renderLab();
    const select = await screen.findByRole('combobox', { name: 'Device' });
    await userEvent.click(screen.getByRole('button', { name: 'Clear' }));

    await userEvent.selectOptions(select, 'Media Player');
    expect(ticked()).toEqual(['KEY_ENTER', 'PowerToggle']);
    await userEvent.selectOptions(select, 'TV');
    expect(ticked()).toEqual(['PowerOn', 'PowerOff', 'Input HDMI 1']);
  });

  it('clears and selects the whole list', async () => {
    renderLab();
    await screen.findByRole('combobox', { name: 'Device' });

    await userEvent.click(screen.getByRole('button', { name: 'Clear' }));
    expect(screen.getByRole('button', { name: 'Send 0 commands' })).toHaveProperty(
      'disabled',
      true,
    );
    await userEvent.click(screen.getByRole('button', { name: 'Select all' }));
    expect(screen.getByRole('button', { name: 'Send 3 commands' })).toBeTruthy();
  });

  it('stops the run when the screen is left', async () => {
    const { run, unmount } = renderLab();
    await screen.findByRole('combobox', { name: 'Device' });
    vi.useFakeTimers();
    await fireEvent.click(screen.getByRole('button', { name: 'Send 3 commands' }));
    expect(run.running).toBe(true);
    expect(screen.getByRole('combobox', { name: 'Device' })).toHaveProperty('disabled', true);

    unmount();

    expect(run).toMatchObject({ running: false, stopped: true });
  });
});
