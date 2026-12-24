import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi, type Mock } from 'vitest';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import { HubError } from '../../../lib/services/http';
import { devicesTab } from '../../../test/harness/devices-tab.svelte';
import { mockHubHttp } from '../../../test/mock-hub-http';
import CombineDevicesScreen from './CombineDevicesScreen.svelte';

const result = {
  ok: true,
  id: '7',
  device: {
    id: '7',
    name: 'TV',
    transports: ['ir', 'bt'],
    commands: [{ name: 'PowerOn' }, { name: 'PowerToggle' }, { name: 'PowerOn (Media Player)' }],
  },
  renamed: [{ deviceId: '2002', from: 'PowerOn', to: 'PowerOn (Media Player)' }],
  activities: 2,
  devices: 0,
  maps: [{ file: 'remote_slot1_map.json', changes: 3 }],
};

function renderScreen(post: Mock = vi.fn(async (): Promise<unknown> => result)) {
  const tab = devicesTab();
  const router = createRouter();
  const navigate = vi.spyOn(router, 'navigate').mockResolvedValue(undefined as never);
  const http = mockHubHttp(async (): Promise<unknown> => ({ version: 1, devices: [] }), post);
  const saveFile = vi.fn();
  render(CombineDevicesScreen, {
    props: { http, inventory: tab.inventory, snackbar: tab.snackbar, saveFile },
    context: routerContext(router),
  });
  return { ...tab, http, post, navigate, saveFile };
}

const list = () => screen.getByRole('group', { name: 'Devices to combine' });
const box = (name: string) =>
  within(list()).getByRole('checkbox', { name: new RegExp(`^${name}`) });

describe('CombineDevicesScreen', () => {
  it('lists every device but Home Assistant ones, ticked in order, the first one naming it', async () => {
    renderScreen();
    await screen.findByRole('group', { name: 'Devices to combine' });
    const names = within(list())
      .getAllByRole('checkbox')
      .map((each) => each.parentElement?.textContent?.trim());
    expect(names).toEqual(['TV', 'Media Player', 'Projector', 'Receiver']);
    expect(screen.getByRole('button', { name: 'Preview' })).toBeDisabled();

    await userEvent.click(box('Media Player'));
    await userEvent.click(box('TV'));
    expect(box('Media Player').parentElement).toHaveTextContent('1');
    expect(box('TV').parentElement).toHaveTextContent('2');
    expect(screen.getByRole('textbox', { name: 'Name of the new device' })).toHaveValue(
      'Media Player',
    );
    expect(screen.getByRole('button', { name: 'Preview' })).toBeEnabled();
    expect(screen.getByRole('button', { name: 'Combine' })).toBeDisabled();
  });

  it('downloads a full backup with its passwords first', async () => {
    const { http, saveFile } = renderScreen();
    await userEvent.click(await screen.findByRole('button', { name: 'Download a full backup' }));
    await waitFor(() => expect(saveFile).toHaveBeenCalled());
    expect(http.get).toHaveBeenCalledWith('/export/bundle?secrets=1', expect.anything());
    expect(saveFile.mock.calls[0][0]).toBe('harmony_backup_bundle_with_passwords.json');
    expect(await screen.findByText(/Backup downloaded/)).toBeInTheDocument();
  });

  it('previews, then combines after the question, and opens the new device', async () => {
    const { post, navigate, snackbar } = renderScreen();
    await screen.findByRole('group', { name: 'Devices to combine' });
    await userEvent.click(box('TV'));
    await userEvent.click(box('Media Player'));
    await userEvent.click(screen.getByRole('button', { name: 'Preview' }));
    expect(post).toHaveBeenCalledWith(
      '/api/devices/combine',
      { sources: ['2001', '2002'], name: 'TV', preview: true },
      expect.anything(),
    );
    const preview = await screen.findByRole('region', { name: 'What will change' });
    expect(preview).toHaveTextContent('3 commands · IR, BT');
    expect(preview).toHaveTextContent(
      'Activities: 2 · Other devices: 0 · Remote maps and layouts: 1',
    );
    expect(preview).toHaveTextContent('“PowerOn” becomes “PowerOn (Media Player)”');

    await userEvent.click(screen.getByRole('button', { name: 'Combine' }));
    const dialog = screen.getByRole('dialog', { name: 'Combine 2 devices?' });
    expect(dialog).toHaveTextContent('TV, Media Player become one device');
    await userEvent.click(within(dialog).getByRole('button', { name: 'Combine' }));
    await waitFor(() => expect(navigate).toHaveBeenCalledWith('/devices/7'));
    expect(post).toHaveBeenLastCalledWith(
      '/api/devices/combine',
      { sources: ['2001', '2002'], name: 'TV', preview: false },
      expect.anything(),
    );
    expect(snackbar.show).toHaveBeenCalledWith('TV is ready.');
  });

  it('shows why the Hub refused, and that nothing changed', async () => {
    renderScreen(
      vi.fn(async (): Promise<unknown> => {
        throw new HubError('http', 'TV and Receiver both use Bluetooth', { status: 400 });
      }),
    );
    await screen.findByRole('group', { name: 'Devices to combine' });
    await userEvent.click(box('Media Player'));
    await userEvent.click(box('Receiver'));
    await userEvent.click(screen.getByRole('button', { name: 'Preview' }));
    expect(await screen.findByText(/both use Bluetooth.*Nothing was changed/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Combine' })).toBeDisabled();
  });

  it('says the result is not known when the combine got no answer', async () => {
    const post = vi.fn(async (_path: string, body: unknown): Promise<unknown> => {
      if ((body as { preview: boolean }).preview) return result;
      throw new HubError('timeout', 'The Hub did not answer within 30000 ms');
    });
    const { inventory } = renderScreen(post);
    await screen.findByRole('group', { name: 'Devices to combine' });
    await userEvent.click(box('TV'));
    await userEvent.click(box('Media Player'));
    await userEvent.click(screen.getByRole('button', { name: 'Preview' }));
    await screen.findByRole('region', { name: 'What will change' });
    const load = vi.spyOn(inventory, 'load');
    await userEvent.click(screen.getByRole('button', { name: 'Combine' }));
    const dialog = screen.getByRole('dialog', { name: 'Combine 2 devices?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Combine' }));
    expect(await screen.findByText(/It may have combined the devices/)).toBeInTheDocument();
    expect(screen.queryByText(/Nothing was changed/)).not.toBeInTheDocument();
    expect(load).toHaveBeenCalled();
  });

  it('needs a new preview after the name changes, and lists renamed inputs', async () => {
    const twice = {
      ...result,
      renamed: [result.renamed[0], { ...result.renamed[0] }],
      inputs: [{ deviceId: '2002', from: 'HDMI 1', to: 'HDMI 1 (Media Player)' }],
      inputSteps: 1,
      powerSteps: 2,
    };
    renderScreen(vi.fn(async (): Promise<unknown> => twice));
    await screen.findByRole('group', { name: 'Devices to combine' });
    await userEvent.click(box('TV'));
    await userEvent.click(box('Media Player'));
    await userEvent.click(screen.getByRole('button', { name: 'Preview' }));
    const preview = await screen.findByRole('region', { name: 'What will change' });
    expect(preview).toHaveTextContent('Input “HDMI 1” becomes “HDMI 1 (Media Player)”');
    expect(preview).toHaveTextContent('Activities where an input becomes a start step: 1');
    expect(preview).toHaveTextContent('Activities that get power steps for the other devices: 2');
    expect(screen.getByRole('button', { name: 'Combine' })).toBeEnabled();
    await userEvent.type(screen.getByRole('textbox', { name: 'Name of the new device' }), ' 2');
    expect(screen.getByRole('button', { name: 'Combine' })).toBeDisabled();
    expect(screen.queryByRole('region', { name: 'What will change' })).not.toBeInTheDocument();
  });
});
