import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { HubWsError } from '../../../lib/services/wsRequests';
import type { Device, HubAck } from '../../../lib/services/types';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import ActionBuilder from './ActionBuilder.svelte';

function renderBuilder(devices: Device[] | null = inventoryFixture.devices, error: unknown = null) {
  const hub = {
    sendCommand: vi.fn(async (): Promise<HubAck> => ({
      type: 'ack',
      action: 'send_command',
      ok: true,
    })),
  };
  const inventory = { devices, error, follow: vi.fn(), load: vi.fn() };
  render(ActionBuilder, { inventory, hub });
  return { hub, inventory };
}

const yaml = () => screen.getByLabelText('Generated YAML');

async function chooseDevice(name: string): Promise<void> {
  await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Device' }), name);
}

async function add(command: string): Promise<void> {
  await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), command);
  await userEvent.click(screen.getByRole('button', { name: 'Add' }));
}

afterEach(() => appSnackbar().clear());

describe('ActionBuilder', () => {
  it('builds the automation step from the queued commands', async () => {
    const { inventory } = renderBuilder();
    expect(inventory.follow).toHaveBeenCalled();
    await chooseDevice('TV');
    expect(screen.queryByLabelText('Generated YAML')).toBeNull();
    await add('PowerOff');
    await add('PowerOn');

    expect(yaml()).toHaveTextContent(
      [
        '- action: script.harmony_send_command',
        'data:',
        'device_id: "2001" # TV',
        'command:',
        '- PowerOff',
        '- PowerOn',
        'delay_secs: 0.4',
        'hold_secs: 0',
      ].join(' '),
    );
    expect(yaml().textContent).toMatch(/^ {6}- action/);
  });

  it('moves, removes and clears the queued commands', async () => {
    renderBuilder();
    await chooseDevice('TV');
    await add('PowerOn');
    await add('PowerOff');
    await userEvent.click(screen.getByRole('button', { name: 'Move PowerOff up' }));
    const queue = screen.getByRole('list', { name: 'Sequence, 2 commands' });
    expect(
      within(queue)
        .getAllByRole('listitem')
        .map((row) => row.textContent),
    ).toEqual([expect.stringContaining('PowerOff'), expect.stringContaining('PowerOn')]);
    await userEvent.click(screen.getByRole('button', { name: 'Remove PowerOff' }));
    expect(screen.getByRole('list', { name: 'Sequence, 1 command' })).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Clear' }));
    expect(screen.getByText('Add one or more commands.')).toBeVisible();
  });

  it('names the device and drops the indent on request', async () => {
    renderBuilder();
    await chooseDevice('Media Player');
    await add('KEY_ENTER');
    await userEvent.click(screen.getByRole('switch', { name: 'Indent for an automation' }));
    await userEvent.click(screen.getByRole('switch', { name: 'Name the device by id' }));
    expect(yaml().textContent).toMatch(/^- action/);
    expect(yaml()).toHaveTextContent('device: "Media Player"');
  });

  it('tests the sequence on the Hub with the same timing', async () => {
    const { hub } = renderBuilder();
    await chooseDevice('Media Player');
    await add('KEY_ENTER');
    await add('KEY_ENTER');
    await userEvent.click(screen.getByRole('button', { name: 'Longer delay' }));
    await userEvent.click(screen.getByRole('button', { name: 'Test on the Hub' }));
    expect(hub.sendCommand).toHaveBeenCalledWith({
      deviceId: '2002',
      command: ['KEY_ENTER', 'KEY_ENTER'],
      num_repeats: 1,
      delay_secs: 0.5,
      hold_secs: 0,
    });
    await waitFor(() => expect(appSnackbar().current?.message).toBe('Sent to the Hub.'));

    appSnackbar().clear();
    hub.sendCommand.mockRejectedValueOnce(new HubWsError('not-open', 'Hub WebSocket is not open'));
    await userEvent.click(screen.getByRole('button', { name: 'Test on the Hub' }));
    await waitFor(() =>
      expect(appSnackbar().current?.message).toBe('Not sent: Hub WebSocket is not open'),
    );
  });

  it('holds each key as long as set, up to the 10 s the script takes, in the step and the test', async () => {
    const { hub } = renderBuilder();
    await chooseDevice('TV');
    await add('PowerOn');
    await userEvent.click(screen.getByRole('button', { name: 'Longer hold' }));
    await userEvent.click(screen.getByRole('button', { name: 'Longer hold' }));
    expect(yaml()).toHaveTextContent('hold_secs: 0.2');

    const hold = screen.getByRole('spinbutton', { name: 'Hold (s)' });
    await userEvent.clear(hold);
    await userEvent.type(hold, '25');
    await userEvent.tab();
    expect(yaml()).toHaveTextContent('hold_secs: 10');
    await userEvent.click(screen.getByRole('button', { name: 'Test on the Hub' }));
    expect(hub.sendCommand).toHaveBeenCalledWith(expect.objectContaining({ hold_secs: 10 }));
  });

  it('offers Retry when the devices cannot be read', async () => {
    const { inventory } = renderBuilder(null, new Error('offline'));
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(inventory.load).toHaveBeenCalled();
  });

  it('lists the devices by name and a name shared by two transports once', async () => {
    renderBuilder();
    const devices = screen.getByRole('combobox', { name: 'Device' });
    expect(
      within(devices)
        .getAllByRole('option')
        .map((option) => option.textContent),
    ).toEqual(['Lamp', 'Media Player', 'Projector', 'Receiver', 'TV']);
    await chooseDevice('Receiver');
    const commands = screen.getByRole('combobox', { name: 'Command' });
    expect(
      within(commands)
        .getAllByRole('option')
        .map((option) => option.textContent),
    ).toEqual(['Play']);
  });
});
