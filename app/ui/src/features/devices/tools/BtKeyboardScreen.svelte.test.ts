import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { flushSync } from 'svelte';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { BtStatusEvent, Device } from '../../../lib/services/types';
import { btSocket } from '../../../test/fixtures/btAck';
import { btStatusFixture } from '../../../test/fixtures/btStatus';
import { memoryStore } from '../../../test/memory-storage';
import { mockHubHttp } from '../../../test/mock-hub-http';
import BtKeyboardScreen from './BtKeyboardScreen.svelte';

const shield: Device = {
  id: '7',
  name: 'Shield',
  type: 'BT',
  commands: [
    { name: 'Home' },
    { id: 'c_1', name: 'Search', raw: 'BT:SCRIPT:# search\nKEY ctrl+f\nTEXT news', isMacro: true },
  ],
};
const tv: Device = { id: '8', name: 'TV', type: 'IR', commands: [{ name: 'Power' }] };

function setup({ role = 'admin' as 'admin' | 'user' } = {}) {
  const http = mockHubHttp(
    async (): Promise<unknown> => structuredClone(btStatusFixture),
    async (): Promise<unknown> => ({ ok: true }),
  );
  const ws = btSocket();
  const hub = $state({ btStatus: null as BtStatusEvent | null, sendAction: ws.sendAction });
  const inventory = { devices: [tv, shield], load: vi.fn(async () => undefined), follow: vi.fn() };
  render(BtKeyboardScreen, {
    http,
    hub,
    inventory,
    session: { role },
    storage: memoryStore(),
  });
  const keys = () => ws.sendAction.mock.calls.map(([action, payload]) => ({ action, ...payload }));
  return { http, ws, hub, inventory, keys, user: userEvent.setup() };
}

const hostPicker = () => screen.getByRole('combobox', { name: 'Send to' });

describe('BtKeyboardScreen', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  afterEach(() => {
    appSnackbar().clear();
  });

  it('sends to the default host, then to the paired host picked', async () => {
    const { http, keys, user } = setup();
    expect(http.get).toHaveBeenCalledWith('/api/bt-status');
    await screen.findByRole('option', { name: 'Media Player (connected)' });
    const keyboard = screen.getByRole('group', { name: 'Keyboard' });

    await user.click(within(keyboard).getByRole('button', { name: 'F5' }));
    await user.selectOptions(hostPicker(), 'Television');
    await user.click(within(keyboard).getByRole('button', { name: 'F5' }));
    expect(screen.getByText('F5 → Television')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Release all' }));

    expect(keys()).toEqual([
      { action: 'bt_key', key: 'f5', keyAction: 'tap' },
      { action: 'bt_key', key: 'f5', keyAction: 'tap', target: 'AA:BB:CC:DD:EE:01' },
      { action: 'bt_key', key: 'release_all', keyAction: 'tap', target: 'AA:BB:CC:DD:EE:01' },
    ]);
  });

  it('goes back to the automatic host when the one picked is no longer paired', async () => {
    const { hub, keys, user } = setup();
    await screen.findByRole('option', { name: 'Television' });
    await user.selectOptions(hostPicker(), 'Television');

    hub.btStatus = { ...btStatusFixture, hosts: btStatusFixture.hosts.slice(1) };
    flushSync();
    await user.click(screen.getByRole('button', { name: 'Up' }));

    expect(hostPicker()).toHaveValue('');
    expect(keys()).toEqual([{ action: 'bt_key', key: 'up', keyAction: 'tap' }]);
  });

  it('runs a macro on the host picked, and shows how it ended', async () => {
    const { keys, user } = setup();
    await screen.findByRole('option', { name: 'Television' });
    await user.selectOptions(hostPicker(), 'Television');
    const script = screen.getByRole('textbox', { name: 'Script' });

    await user.type(script, 'KEY home{Enter}TEXT hi');
    const gap = screen.getByRole('spinbutton', { name: 'Gap between steps (ms)' });
    await user.clear(gap);
    await user.type(gap, '0');
    await user.click(screen.getByRole('button', { name: 'Run' }));

    expect(await screen.findByText('Macro finished')).toBeInTheDocument();
    expect(keys()).toEqual([
      { action: 'bt_key', key: 'home', keyAction: 'tap', target: 'AA:BB:CC:DD:EE:01' },
      { action: 'bt_text', text: 'hi', target: 'AA:BB:CC:DD:EE:01' },
    ]);
  });

  it('says which line is wrong and runs nothing', async () => {
    const { user } = setup();
    await user.type(screen.getByRole('textbox', { name: 'Script' }), 'KEY home{Enter}WAIT soon');

    expect(screen.getByText('Line 2: WAIT takes 0 to 10000 milliseconds.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Run' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Save' })).toBeDisabled();
  });

  it('refuses a gap out of range', async () => {
    const { user } = setup();
    await user.type(screen.getByRole('textbox', { name: 'Script' }), 'KEY home');
    const gap = screen.getByRole('spinbutton', { name: 'Gap between steps (ms)' });

    await user.clear(gap);
    await user.type(gap, '20000');

    expect(screen.getByText('0 to 10000 ms.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Run' })).toBeDisabled();
  });

  it('saves the macro as a command of the device chosen, then reads the devices again', async () => {
    const { http, inventory, user } = setup();
    await user.type(screen.getByRole('textbox', { name: 'Script' }), 'KEY enter');
    await user.selectOptions(screen.getByRole('combobox', { name: 'Device' }), 'Shield');
    await user.type(screen.getByRole('textbox', { name: 'Command name' }), ' Confirm ');

    await user.click(screen.getByRole('button', { name: 'Save' }));

    expect(http.post).toHaveBeenCalledWith('/bt/command', {
      deviceId: '7',
      name: 'Confirm',
      script: 'KEY enter',
    });
    expect(inventory.load).toHaveBeenCalled();
    expect(appSnackbar().current?.message).toBe('Confirm saved on Shield');
    expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveValue('');
  });

  it('refuses a script longer than the Hub stores whole', async () => {
    const { user } = setup();
    const script = screen.getByRole('textbox', { name: 'Script' });

    await user.click(script);
    await user.paste(Array.from({ length: 100 }, () => 'KEY ctrl+f').join('\n') + '\nKEY enter');

    expect(screen.getByText('At most 1013 bytes, as the Hub stores it.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Save' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Run' })).toBeEnabled();
  });

  it('lists the saved macros: a tap opens one, delete asks first', async () => {
    const { http, inventory, user } = setup();
    const saved = screen.getByRole('list', { name: 'Shield' });

    await user.click(within(saved).getByRole('button', { name: /^Search/ }));
    expect(screen.getByRole('textbox', { name: 'Script' })).toHaveValue(
      '# search\nKEY ctrl+f\nTEXT news',
    );
    expect(within(saved).getByText('KEY ctrl+f')).toBeInTheDocument();

    await user.click(within(saved).getByRole('button', { name: 'Delete Search' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Delete Search?' });
    expect(dialog).toHaveTextContent('It goes from the commands of Shield.');
    await user.click(within(dialog).getByRole('button', { name: 'Delete' }));

    expect(http.post).toHaveBeenCalledWith('/api/command-delete', {
      deviceId: '7',
      command: 'Search',
      commandId: 'c_1',
    });
    expect(inventory.load).toHaveBeenCalled();
  });

  it('lets the user role type and run macros, not save or delete them', async () => {
    setup({ role: 'user' });

    expect(screen.getByRole('button', { name: 'Run' })).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Save' })).toBeNull();
    expect(screen.queryByRole('button', { name: 'Delete Search' })).toBeNull();
  });
});
