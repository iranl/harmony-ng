import { render, screen, within } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import { inventoryFixture } from '../../test/fixtures/inventory';
import { devicesTab } from '../../test/harness/devices-tab.svelte';
import HiddenDevicesScreen from './HiddenDevicesScreen.svelte';

function renderScreen(tab = devicesTab()) {
  render(HiddenDevicesScreen, { props: { inventory: tab.inventory, hub: tab.hub } });
  return tab;
}

describe('HiddenDevicesScreen', () => {
  it('lists the hidden devices only, each leading to its page', async () => {
    renderScreen();

    const list = await screen.findByRole('list', { name: 'Hidden devices' });
    const rows = within(list).getAllByRole('link');
    expect(rows).toHaveLength(1);
    expect(rows[0]).toHaveTextContent('Projector');
    expect(rows[0]).toHaveAttribute('href', '#/devices/2003');
  });

  it('says so once the last hidden device is shown again', async () => {
    const { hub, inventoryHttp } = renderScreen();
    await screen.findByRole('list', { name: 'Hidden devices' });

    inventoryHttp.get.mockResolvedValueOnce({
      devices: inventoryFixture.devices.map((d) => ({ ...d, hideInDevicesTab: false })),
    });
    hub.changeDevices();

    expect(await screen.findByText('No device is hidden from the Devices tab.')).toBeTruthy();
    expect(screen.queryByRole('list')).toBeNull();
  });
});
