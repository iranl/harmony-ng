import { fireEvent, render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { flushSync } from 'svelte';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { setLocale } from '../../../lib/i18n/index.svelte';
import { BT_TEXT_WAIT_MS } from '../../../lib/services/bluetooth';
import type { BtStatusEvent, Device } from '../../../lib/services/types';
import { btSocket } from '../../../test/fixtures/btAck';
import { btStatusFixture } from '../../../test/fixtures/btStatus';
import { memoryStore } from '../../../test/memory-storage';
import { mockHubHttp } from '../../../test/mock-hub-http';
import { DEFAULT_GAP_MS } from './bt-macro.svelte';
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
const box: Device = {
  id: '9',
  name: 'Box',
  type: 'Combined',
  transports: ['ir', 'plugin'],
  commands: [{ name: 'PowerOn' }],
};

function setup({ role = 'admin' as 'admin' | 'user' } = {}) {
  const http = mockHubHttp(
    async (): Promise<unknown> => structuredClone(btStatusFixture),
    async (): Promise<unknown> => ({ ok: true }),
  );
  const ws = btSocket();
  const hub = $state({ btStatus: null as BtStatusEvent | null, sendAction: ws.sendAction });
  const inventory = {
    devices: [tv, shield, box],
    load: vi.fn(async () => undefined),
    follow: vi.fn(),
  };
  const view = render(BtKeyboardScreen, {
    http,
    hub,
    inventory,
    session: { role },
    storage: memoryStore(),
  });
  const keys = () => ws.sendAction.mock.calls.map(([action, payload]) => ({ action, ...payload }));
  return { http, ws, hub, inventory, keys, view, user: userEvent.setup() };
}

const hostPicker = () => screen.getByRole('combobox', { name: 'Send to' });

describe('BtKeyboardScreen', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  afterEach(() => {
    vi.useRealTimers();
    appSnackbar().clear();
  });

  it('sends to the connected host first, always by its address, then to the host picked', async () => {
    const { http, keys, user } = setup();
    expect(http.get).toHaveBeenCalledWith('/api/bt-status');
    await screen.findByRole('option', { name: 'Media Player (connected)' });
    expect(hostPicker()).toHaveValue('AA:BB:CC:DD:EE:FF');
    const keyboard = screen.getByRole('group', { name: 'Keyboard' });

    await user.click(within(keyboard).getByRole('button', { name: 'F5' }));
    await user.selectOptions(hostPicker(), 'Television');
    await user.click(within(keyboard).getByRole('button', { name: 'F5' }));
    expect(screen.getByText(/^F5 → Television/)).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Release all' }));

    expect(keys()).toEqual([
      { action: 'bt_key', key: 'f5', keyAction: 'tap', target: 'AA:BB:CC:DD:EE:FF' },
      { action: 'bt_key', key: 'f5', keyAction: 'tap', target: 'AA:BB:CC:DD:EE:01' },
      { action: 'bt_key', key: 'release_all', keyAction: 'tap', target: 'AA:BB:CC:DD:EE:01' },
    ]);
  });

  it('keeps the host picked and the script being typed while the Hub pushes its state (UI_INVENTORY 19.04)', async () => {
    const { hub, user } = setup();
    await screen.findByRole('option', { name: 'Media Player (connected)' });
    await user.selectOptions(hostPicker(), 'Television');
    const script = screen.getByRole('textbox', { name: 'Script' });
    await user.type(script, 'KEY home');

    hub.btStatus = { ...structuredClone(btStatusFixture), type: 'bt_status', seq: 2, ts: 2 };
    hub.btStatus = { ...structuredClone(btStatusFixture), type: 'bt_status', seq: 3, ts: 3 };
    flushSync();

    expect(script).toHaveValue('KEY home');
    expect(script).toHaveFocus();
    expect(hostPicker()).toHaveValue('AA:BB:CC:DD:EE:01');
  });

  it('lists the paired hosts with an address only', async () => {
    const { hub } = setup();
    hub.btStatus = {
      ...btStatusFixture,
      hosts: [
        ...btStatusFixture.hosts,
        { addr: '', name: 'No address', connected: false, paired: true },
        { addr: 'AA:BB:CC:DD:EE:02', name: 'Only named', connected: false, paired: false },
      ],
    };
    flushSync();

    expect(
      within(hostPicker())
        .getAllByRole('option')
        .map((option) => option.textContent),
    ).toEqual(['Television', 'Media Player (connected)']);
  });

  it('picks the host the Hub’s keys go to first, then a connected one', async () => {
    const { hub } = setup();
    const [television, player] = btStatusFixture.hosts;
    // Two connected hosts: the status's `host` is the second.
    hub.btStatus = {
      ...btStatusFixture,
      host: { ...btStatusFixture.host, addr: player.addr },
      hosts: [{ ...television, connected: true }, player],
    };
    flushSync();
    expect(hostPicker()).toHaveValue(player.addr);

    // `host` not connected: the first connected host, after one that is not.
    hub.btStatus = {
      ...btStatusFixture,
      host: { ...btStatusFixture.host, addr: television.addr, connected: false },
      hosts: [television, player],
    };
    flushSync();
    expect(hostPicker()).toHaveValue(player.addr);
  });

  it('sends nothing without a paired host, and says so', async () => {
    const { hub, keys, user } = setup();
    hub.btStatus = { ...btStatusFixture, host: null, hosts: [] };
    flushSync();

    expect(
      screen.getByText('No paired host: pair one in Settings, Bluetooth, to type on it.'),
    ).toBeInTheDocument();
    expect(screen.queryByRole('group', { name: 'Keyboard' })).toBeNull();
    await user.type(screen.getByRole('textbox', { name: 'Script' }), 'KEY home');
    expect(screen.getByRole('button', { name: 'Run' })).toBeDisabled();
    expect(keys()).toEqual([]);
  });

  it('goes back to the connected host when the one picked is no longer paired', async () => {
    const { hub, keys, user } = setup();
    await screen.findByRole('option', { name: 'Television' });
    await user.selectOptions(hostPicker(), 'Television');

    hub.btStatus = { ...btStatusFixture, hosts: btStatusFixture.hosts.slice(1) };
    flushSync();
    await user.click(screen.getByRole('button', { name: 'Up' }));

    expect(hostPicker()).toHaveValue('AA:BB:CC:DD:EE:FF');
    expect(keys()).toEqual([
      { action: 'bt_key', key: 'up', keyAction: 'tap', target: 'AA:BB:CC:DD:EE:FF' },
    ]);
  });

  it('runs a macro on the host picked, and shows how it ended', async () => {
    const { keys, user } = setup();
    await screen.findByRole('option', { name: 'Television' });
    const script = screen.getByRole('textbox', { name: 'Script' });

    await user.type(script, 'KEY home{Enter}TEXT hi');
    const gap = screen.getByRole('spinbutton', { name: 'Gap between steps (ms)' });
    await user.clear(gap);
    await user.type(gap, '0');
    await user.click(screen.getByRole('button', { name: 'Run' }));

    expect(await screen.findByText('Macro finished')).toBeInTheDocument();
    expect(keys()).toEqual([
      { action: 'bt_key', key: 'home', keyAction: 'tap', target: 'AA:BB:CC:DD:EE:FF' },
      { action: 'bt_text', text: 'hi', target: 'AA:BB:CC:DD:EE:FF' },
    ]);
  });

  it('runs a macro once the text typed from the keyboard is typed', async () => {
    const { keys, user } = setup();
    await screen.findByRole('option', { name: 'Television' });
    await user.type(screen.getByRole('textbox', { name: 'Text to type' }), 'hello world');
    await user.type(screen.getByRole('textbox', { name: 'Script' }), 'KEY enter');
    vi.useFakeTimers();

    await fireEvent.click(screen.getByRole('button', { name: 'Send' }));
    await fireEvent.click(screen.getByRole('button', { name: 'Run' }));
    // The Hub types the eleven characters first: the key waits for them.
    await vi.advanceTimersByTimeAsync(11 * BT_TEXT_WAIT_MS - 1);
    expect(keys().map(({ action }) => action)).toEqual(['bt_text']);

    await vi.advanceTimersByTimeAsync(1);
    expect(screen.getByText('Macro finished')).toBeInTheDocument();
    expect(keys().map(({ action }) => action)).toEqual(['bt_text', 'bt_key']);
  });

  it('runs no macro on a host that would type nothing of it, and says why', async () => {
    const { hub, keys, user } = setup();
    hub.btStatus = btStatusFixture;
    await screen.findByRole('option', { name: 'Television' });
    await user.selectOptions(hostPicker(), 'Television');
    await user.type(screen.getByRole('textbox', { name: 'Script' }), 'TEXT hi');

    const run = screen.getByRole('button', { name: 'Run' });
    expect(run).toBeDisabled();
    expect(
      screen.getByText(
        'Television is not connected: the Hub would type nothing of this macro. Connect it first.',
      ),
    ).toBeInTheDocument();

    // Connected, but a media host: it types no text.
    hub.btStatus = {
      ...btStatusFixture,
      hosts: btStatusFixture.hosts.map((each) => ({ ...each, connected: true })),
    };
    flushSync();
    expect(
      screen.getByText(
        "Television has no keyboard page: the Hub would type none of the macro's text.",
      ),
    ).toBeInTheDocument();
    expect(run).toBeDisabled();
    expect(keys()).toEqual([]);
  });

  it('names the step and host a run ended on when its host went away', async () => {
    const { hub, keys, user } = setup();
    hub.btStatus = btStatusFixture;
    await screen.findByRole('option', { name: 'Media Player (connected)' });
    const script = screen.getByRole('textbox', { name: 'Script' });
    await user.type(script, 'KEY a{Enter}WAIT 100{Enter}KEY b');
    const gap = screen.getByRole('spinbutton', { name: 'Gap between steps (ms)' });
    await user.clear(gap);
    await user.type(gap, '0');
    vi.useFakeTimers();
    await fireEvent.click(screen.getByRole('button', { name: 'Run' }));
    await vi.advanceTimersByTimeAsync(0);
    expect(screen.getByText('Step 2 of 3')).toBeInTheDocument();

    // Media Player goes away: the screen moves to Television, which is not connected either.
    hub.btStatus = {
      ...btStatusFixture,
      host: { ...btStatusFixture.host, connected: false },
      hosts: btStatusFixture.hosts.map((each) => ({ ...each, connected: false })),
    };

    await vi.advanceTimersByTimeAsync(100);
    expect(
      screen.getByText(
        'Step 3 not sent: Media Player is not connected: the Hub would type nothing of this macro. Connect it first.',
      ),
    ).toBeInTheDocument();
    expect(keys()).toEqual([
      { action: 'bt_key', key: 'a', keyAction: 'tap', target: 'AA:BB:CC:DD:EE:FF' },
    ]);

    vi.useRealTimers();
    // Another script forgets how the run ended: the line says why Run is off.
    await user.type(script, '{Enter}KEY c');
    expect(
      screen.getByText(
        'Television is not connected: the Hub would type nothing of this macro. Connect it first.',
      ),
    ).toBeInTheDocument();
  });

  it('stops a running macro on Stop, before its next step', async () => {
    const { keys, user } = setup();
    await screen.findByRole('option', { name: 'Television' });
    await user.type(screen.getByRole('textbox', { name: 'Script' }), 'WAIT 200{Enter}KEY home');
    vi.useFakeTimers();
    await fireEvent.click(screen.getByRole('button', { name: 'Run' }));

    await fireEvent.click(screen.getByRole('button', { name: 'Stop' }));
    expect(screen.getByText('Macro stopped')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Run' })).toBeEnabled();
    await vi.advanceTimersByTimeAsync(200 + DEFAULT_GAP_MS);
    expect(keys()).toEqual([]);
  });

  it('stops the macro when the screen goes', async () => {
    const { keys, view, user } = setup();
    await screen.findByRole('option', { name: 'Television' });
    await user.type(screen.getByRole('textbox', { name: 'Script' }), 'WAIT 200{Enter}KEY home');
    vi.useFakeTimers();
    await fireEvent.click(screen.getByRole('button', { name: 'Run' }));

    view.unmount();
    await vi.advanceTimersByTimeAsync(200 + DEFAULT_GAP_MS);

    expect(keys()).toEqual([]);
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

  it('refuses a script longer than the Hub stores whole: 1013 bytes go, 1014 do not', async () => {
    const { user } = setup();
    const script = screen.getByRole('textbox', { name: 'Script' });
    await user.type(screen.getByRole('textbox', { name: 'Command name' }), 'Long');
    // 92 lines of 11 bytes, then one of 1: 1013 bytes.
    const lines = Array.from({ length: 92 }, () => 'KEY ctrl+f\n').join('');

    await user.click(script);
    await user.paste(`${lines}#`);
    expect(screen.getByRole('button', { name: 'Save' })).toBeEnabled();

    await user.type(script, '#');
    expect(screen.getByText('At most 1013 bytes, as the Hub stores it.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Save' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Run' })).toBeEnabled();
  });

  it('never saves over another command of the device, and asks before replacing a macro', async () => {
    const { http, user } = setup();
    await user.type(screen.getByRole('textbox', { name: 'Script' }), 'KEY enter');
    await user.selectOptions(screen.getByRole('combobox', { name: 'Device' }), 'Shield');
    const name = screen.getByRole('textbox', { name: 'Command name' });

    // As saved: trimmed.
    await user.type(name, 'Home ');
    expect(
      screen.getByText('Shield already has a command Home: pick another name.'),
    ).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Save' })).toBeDisabled();

    // A Combined device matches a name with case ignored.
    await user.selectOptions(screen.getByRole('combobox', { name: 'Device' }), 'Box');
    await user.clear(name);
    await user.type(name, 'poweron');
    expect(
      screen.getByText('Box already has a command poweron: pick another name.'),
    ).toBeInTheDocument();
    await user.selectOptions(screen.getByRole('combobox', { name: 'Device' }), 'Shield');

    // Shield is not Combined: the Hub matches the exact name, so the macro keeps its own.
    await user.clear(name);
    await user.type(name, 'search');
    await user.click(screen.getByRole('button', { name: 'Save' }));
    const dialog = screen.getByRole('dialog', { name: 'Replace Search?' });
    expect(http.post).not.toHaveBeenCalled();
    await user.click(within(dialog).getByRole('button', { name: 'Replace' }));

    expect(http.post).toHaveBeenCalledWith('/bt/command', {
      deviceId: '7',
      name: 'Search',
      script: 'KEY enter',
    });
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
