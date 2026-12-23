/**
 * The whole window over the real IPC layer (lib/backend.ts), with Tauri's IPC mocked: the mock
 * plays the backend's side of the contract as the fake installers (tests/fake_install_hub.py,
 * tests/fake_install_remote.py) would, so each test walks a scenario through the screens the way a user does.
 */
import type { Channel } from '@tauri-apps/api/core';
import { emit } from '@tauri-apps/api/event';
import { clearMocks, mockIPC } from '@tauri-apps/api/mocks';
import { cleanup, render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import App from './App.svelte';
import type { FoundHub, InstallEvent, Output, Reply, Setup } from './lib/backend';
import { LIVING_ROOM, READY, STOCK_HUB } from './test/fake-backend';

/** What the installer sends, up to and including each prompt; the next part waits for its answer. */
type Scenario = Output[][];

const ev = (event: InstallEvent): Output => ({ kind: 'event', event });
const stepOut = (
  id: Extract<InstallEvent, { type: 'step' }>['id'],
  status: Extract<InstallEvent, { type: 'step' }>['status'],
  message: string,
  percent?: number,
) => ev({ type: 'step', id, status, message, percent });

const OK: Scenario = [
  [
    stepOut('detect', 'start', 'Looking for a Hub'),
    ev({ type: 'log', level: 'debug', source: 'usb', message: 'HID 046d:c129 → GET_REPORT 0x01' }),
    ev({ type: 'log', level: 'debug', source: 'hub', message: '0x01 0x10 harmony hub 4.15.250' }),
    // install_hub.py's own prompts and default types.
    ev({
      type: 'prompt',
      id: 'method',
      kind: 'choice',
      label: 'How is the Hub connected?',
      default: 'usb',
      choices: [
        { value: 'usb', label: 'USB cable' },
        { value: 'lan', label: 'Network (LAN)' },
      ],
    }),
  ],
  [
    stepOut('detect', 'done', 'Harmony Hub found (USB)'),
    stepOut('wifi', 'start', 'Wi-Fi details for the Hub'),
    ev({
      type: 'prompt',
      id: 'wifi_setup',
      kind: 'confirm',
      label: "Set the Hub's Wi-Fi now?",
      default: false,
    }),
  ],
  [ev({ type: 'prompt', id: 'wifi_password', kind: 'secret', label: 'Wi-Fi password' })],
  [
    stepOut('wifi', 'done', 'Hub joins Home'),
    ev({ type: 'log', level: 'info', message: 'Wi-Fi Home: password of 7 characters' }),
    ev({ type: 'log', level: 'debug', source: 'ssh', message: '$ cat /proc/mtd' }),
    ev({
      type: 'log',
      level: 'debug',
      source: 'hub',
      message: `${'mtd0: 00800000 '.repeat(128)} … (+2051 bytes)`,
    }),
    stepOut('root', 'done', 'Root shell open'),
    stepOut('backup', 'progress', 'Saving the stock firmware', 50),
    stepOut('backup', 'done', 'Stock backup verified'),
    ev({
      type: 'prompt',
      id: 'battery',
      kind: 'confirm',
      label: 'Is the Hub powered from a battery-backed source?',
      default: false,
    }),
  ],
  [
    stepOut('kernel6', 'start', 'Switching to the Linux 6.18 system'),
    stepOut('kernel6', 'done', 'Linux 6.18 written'),
    stepOut('deploy', 'start', 'Copying Harmony-NG to the Hub'),
    stepOut('deploy', 'done', 'Harmony-NG installed'),
    stepOut('verify', 'done', 'The web UI answers'),
    ev({
      type: 'result',
      status: 'ok',
      hub: { address: '192.0.2.10', web_ui: 'http://192.0.2.10/app/' },
      backup: '/home/user/harmony-ng-backups/hub-stock.tar',
    }),
  ],
];

const FAIL_ROOT: Scenario = [
  [
    stepOut('detect', 'done', 'Harmony Hub found (USB)'),
    stepOut('wifi', 'skipped', 'Wi-Fi already set'),
    stepOut('root', 'failed', 'The Hub did not answer'),
    ev({
      type: 'result',
      status: 'failed',
      error: {
        step: 'root',
        code: 'usb_timeout',
        message: 'The Hub did not answer on USB.',
        hint: 'Unplug the Hub, wait 10 seconds, plug it in again and retry.',
      },
      // The address the run reached, so a retry can name the Hub; the web UI only comes with ok.
      hub: { address: '192.0.2.10' },
    }),
  ],
];

const ICONS_DURING_DEPLOY: Scenario = [
  [
    stepOut('detect', 'done', 'Hub at 192.0.2.10 answers over SSH'),
    stepOut('deploy', 'start', 'Copying Harmony-NG to the Hub'),
    ev({ type: 'prompt', id: 'icons', kind: 'confirm', label: 'Download the icon pack?' }),
  ],
];

const RESUME: Scenario = [
  [
    stepOut('detect', 'done', 'Harmony Hub found (LAN)'),
    stepOut('wifi', 'skipped', 'Already done on this Hub'),
    stepOut('root', 'skipped', 'Already done on this Hub'),
    stepOut('backup', 'skipped', 'Already done on this Hub'),
    stepOut('kernel6', 'skipped', 'Already done on this Hub'),
    stepOut('deploy', 'progress', 'Copying Harmony-NG to the Hub', 60),
  ],
];

const KERNEL6_REQUIRED: Scenario = [
  [
    stepOut('detect', 'done', 'Harmony Hub found (USB)'),
    stepOut('kernel6', 'failed', 'This Hub runs the stock kernel'),
    ev({
      type: 'result',
      status: 'failed',
      error: {
        step: 'kernel6',
        code: 'kernel6_required',
        message: 'Harmony-NG needs the Linux 6.18 system on this Hub.',
        hint: 'Run the install again with the Linux 6.18 system.',
      },
    }),
  ],
];

const HUB_OK = ev({
  type: 'result',
  status: 'ok',
  hub: { address: '192.0.2.10', web_ui: 'http://192.0.2.10/app/' },
});

// Prompt ids and error codes this window has no list of: it goes by `kind`, message and hint.
const TOOL_CONFIRM: Scenario = [
  [
    stepOut('backup', 'start', 'Saving the stock firmware'),
    ev({
      type: 'prompt',
      id: 'tool_confirm',
      kind: 'confirm',
      label: 'A backup of this Hub exists. Keep it and skip this step?',
    }),
  ],
  [stepOut('backup', 'skipped', 'Stock backup kept'), HUB_OK],
];

const FALLBACK_WIFI: Scenario = [
  [
    stepOut('wifi', 'start', 'Wi-Fi details for the Hub'),
    ev({
      type: 'prompt',
      id: 'fallback_wifi_ssid',
      kind: 'text',
      label: 'Fallback Wi-Fi network name',
    }),
  ],
  [
    ev({
      type: 'prompt',
      id: 'fallback_wifi_password',
      kind: 'secret',
      label: 'Fallback Wi-Fi password',
    }),
  ],
  [
    ev({ type: 'log', level: 'info', message: 'fallback Wi-Fi Guest: password of 7 characters' }),
    stepOut('wifi', 'done', 'Fallback network Guest set'),
    HUB_OK,
  ],
];

const NO_SSH_CLIENT: Scenario = [
  [
    stepOut('detect', 'start', 'Looking for a Hub'),
    ev({ type: 'log', level: 'error', source: 'tool', message: 'ssh: command not found' }),
    stepOut('detect', 'failed', 'No SSH client on this computer'),
    ev({
      type: 'result',
      status: 'failed',
      error: {
        step: 'detect',
        code: 'no_ssh_client',
        message: 'This computer has no SSH client.',
        hint: 'Install OpenSSH, then run the install again.',
      },
    }),
  ],
];

/** install_remote.py on a stock remote: its own steps, the switch asked, a remote in the result. */
const REMOTE_OK: Scenario = [
  [
    stepOut('detect', 'done', 'Harmony Elite on USB, original firmware 4.15.330'),
    ev({ type: 'log', level: 'debug', source: 'remote', message: 'USB_HID: Harmony Remote' }),
    stepOut('root', 'done', 'Root SSH works at 192.168.2.1'),
    stepOut('backup', 'done', 'Saved and checked: /b/remote_backup_1.tar'),
    stepOut('kernel6', 'start', 'Installing what the switch needs on the original kernel'),
    ev({
      type: 'prompt',
      id: 'switch',
      kind: 'confirm',
      label: 'The remote restarts on the Linux 6.18 system. Continue?',
      key: 'prompt.remote_switch',
      default: false,
    }),
  ],
  [
    stepOut('kernel6', 'done', 'The remote runs the Linux 6.18 system'),
    stepOut('deploy', 'done', 'Harmony-NG deployed'),
    stepOut('verify', 'done', 'remote_ui runs'),
    ev({
      type: 'result',
      status: 'ok',
      remote: { address: '192.168.2.1', version: '4.1.0', paired: true },
      backup: '/b/remote_backup_1.tar',
    }),
  ],
];

interface Ipc {
  calls: { cmd: string; args: unknown }[];
  replies: Reply[];
  /** What `setup` answers; a test can change it before the window loads. */
  setup: Setup;
  /** What `discover` answers: the Hubs on the network. */
  hubs: FoundHub[];
}

/** Mocks the IPC: each `start` plays the next scenario of `runs`. */
function mockBackend(...runs: Scenario[]): Ipc {
  const ipc: Ipc = { calls: [], replies: [], setup: READY, hubs: [] };
  let channel: Channel<Output> | null = null;
  let parts: Output[][] = [];

  function playNext(): void {
    const part = parts.shift() ?? [];
    for (const output of part) channel?.onmessage(output);
  }

  mockIPC(
    (cmd, args) => {
      ipc.calls.push({ cmd, args });
      const payload = args as Record<string, unknown>;
      switch (cmd) {
        case 'setup':
          return ipc.setup;
        case 'discover':
          return ipc.hubs;
        case 'start':
          channel = payload.onOutput as Channel<Output>;
          parts = [...(runs.shift() ?? [])];
          // As the backend does: the outputs come after the command returns.
          queueMicrotask(playNext);
          return null;
        case 'answer': {
          const reply = payload.reply as Reply;
          ipc.replies.push(reply);
          if ('cancel' in reply) {
            // As install_hub.py ends a cancelled prompt: with a message and a hint.
            const error = {
              step: 'wifi' as const,
              code: 'cancelled',
              message: 'Cancelled: nothing more was done.',
              hint: 'Run the install again.',
            };
            queueMicrotask(() =>
              channel?.onmessage(ev({ type: 'result', status: 'cancelled', error })),
            );
          } else {
            queueMicrotask(playNext);
          }
          return null;
        }
        case 'cancel':
          queueMicrotask(() => channel?.onmessage({ kind: 'stopped' }));
          return null;
        case 'plugin:dialog|save':
          return '/home/user/harmony-ng-install.log';
        default:
          return null;
      }
    },
    { shouldMockEvents: true },
  );
  // The event mock leaves out what unlistening calls when the window unmounts.
  Object.assign(window.__TAURI_EVENT_PLUGIN_INTERNALS__, { unregisterListener: () => {} });
  return ipc;
}

function commands(ipc: Ipc, cmd: string): unknown[] {
  return ipc.calls.filter((call) => call.cmd === cmd).map((call) => call.args);
}

async function startInstall(): Promise<void> {
  render(App);
  await userEvent.click(await screen.findByRole('button', { name: 'Start' }));
}

afterEach(async () => {
  // Unmount, and let the window unlisten, while the mocks still answer.
  cleanup();
  await new Promise((resolve) => setTimeout(resolve));
  clearMocks();
});

describe('the installer window', () => {
  it('installs from start to done, answering every kind of prompt', async () => {
    const ipc = mockBackend(OK);
    render(App);
    const start = await screen.findByRole('button', { name: 'Start' });
    expect(screen.getByRole('heading', { name: 'What do you want to install?' })).not.toHaveFocus();
    await userEvent.click(start);
    expect(commands(ipc, 'start')[0]).toMatchObject({ script: READY.script });

    const method = await screen.findByRole('dialog', { name: 'Find the Hub' });
    // The choice's default is selected.
    expect(within(method).getByRole('radio', { name: 'USB cable' })).toBeChecked();
    await userEvent.click(within(method).getByRole('button', { name: 'Continue' }));

    const wifiSetup = await screen.findByRole('dialog', { name: 'Wi-Fi' });
    await userEvent.click(within(wifiSetup).getByRole('button', { name: 'Yes' }));
    const wifi = await screen.findByLabelText('Wi-Fi password');
    await userEvent.type(wifi, 'hunter2{Enter}');

    // Between two steps, the sheet carries the window's title.
    const battery = await screen.findByRole('dialog', { name: 'Installing Harmony-NG' });
    expect(within(battery).getByText(/battery-backed source/)).toBeInTheDocument();
    await userEvent.click(within(battery).getByRole('button', { name: 'Yes' }));

    expect(await screen.findByRole('heading', { name: 'Harmony-NG is installed' })).toHaveFocus();
    expect(ipc.replies).toEqual([
      { id: 'method', value: 'usb' },
      { id: 'wifi_setup', value: true },
      { id: 'wifi_password', value: 'hunter2' },
      { id: 'battery', value: true },
    ]);
    expect(screen.getByText('/home/user/harmony-ng-backups/hub-stock.tar')).toBeInTheDocument();

    // The debug log shows what was sent and the Hub's replies, never the secret typed.
    const log = screen.getByRole('log', { name: 'Debug log' });
    expect(log).toHaveTextContent('password of 7 characters');
    expect(log).not.toHaveTextContent('$ cat /proc/mtd');
    await userEvent.click(screen.getByRole('button', { name: 'Debug' }));
    expect(log).toHaveTextContent('$ cat /proc/mtd');
    expect(log).toHaveTextContent('(+2051 bytes)');
    expect(document.body).not.toHaveTextContent('hunter2');
    await userEvent.click(screen.getByRole('button', { name: 'Open the web UI' }));
    expect(commands(ipc, 'plugin:opener|open_url')).toEqual([
      expect.objectContaining({ url: 'http://192.0.2.10/app/' }),
    ]);
  });

  it('fails at root, exports the log, and retries into a resumed run', async () => {
    const ipc = mockBackend(FAIL_ROOT, RESUME);
    await startInstall();
    expect(await screen.findByRole('heading', { name: 'The install stopped' })).toBeInTheDocument();
    expect(screen.getByText('At the step Open the Hub')).toBeInTheDocument();
    expect(screen.getByText(/plug it in again and retry/)).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Export log' }));
    expect(commands(ipc, 'export_log')).toEqual([
      { path: '/home/user/harmony-ng-install.log', summary: [] },
    ]);
    expect(await screen.findByText(/Log saved to/)).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(
      await screen.findByRole('heading', { name: 'Installing Harmony-NG' }),
    ).toBeInTheDocument();
    // The retry names the Hub the first run reached, so the installer can resume on it.
    expect(commands(ipc, 'start')).toMatchObject([
      { options: { hubIp: null } },
      { options: { hubIp: '192.0.2.10' } },
    ]);
    const steps = screen.getByRole('list', { name: 'Install steps' });
    expect(await within(steps).findAllByText('Skipped')).toHaveLength(4);
    expect(within(steps).getByText('60%')).toBeInTheDocument();
  });

  it('updates a Harmony-NG Hub found on the network at its address', async () => {
    const ipc = mockBackend(RESUME);
    ipc.hubs = [LIVING_ROOM, STOCK_HUB];
    render(App);
    const update = await screen.findByRole('button', {
      name: 'Update Living Room over the network',
    });
    expect(commands(ipc, 'discover')).toEqual([{ script: READY.script }]);
    await userEvent.click(update);
    expect(
      await screen.findByRole('heading', { name: 'Installing Harmony-NG' }),
    ).toBeInTheDocument();
    expect(commands(ipc, 'start')).toMatchObject([{ options: { hubIp: '192.0.2.10' } }]);
    const steps = screen.getByRole('list', { name: 'Install steps' });
    expect(await within(steps).findAllByText('Skipped')).toHaveLength(4);
  });

  it('retries without the Hub once the user says to use another one', async () => {
    const ipc = mockBackend(FAIL_ROOT, RESUME);
    await startInstall();
    expect(await screen.findByText('Hub address for the next run: 192.0.2.10')).toBeInTheDocument();
    expect(screen.getByText('Retry runs the install again.')).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Forget this address' }));
    expect(screen.queryByText('Hub address for the next run: 192.0.2.10')).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(
      await screen.findByRole('heading', { name: 'Installing Harmony-NG' }),
    ).toBeInTheDocument();
    expect(commands(ipc, 'start')).toMatchObject([
      { options: { hubIp: null } },
      { options: { hubIp: null } },
    ]);
  });

  it('lists Linux 6.18 before the deploy, and says when a Hub needs it', async () => {
    mockBackend(KERNEL6_REQUIRED);
    await startInstall();
    expect(await screen.findByRole('heading', { name: 'The install stopped' })).toBeInTheDocument();
    expect(screen.getByText('At the step Linux 6.18 system')).toBeInTheDocument();
    expect(
      screen.getByText('Run the install again with the Linux 6.18 system.'),
    ).toBeInTheDocument();
  });

  it('lists the steps in the order the installer runs them', async () => {
    mockBackend(RESUME);
    await startInstall();
    const steps = screen.getByRole('list', { name: 'Install steps' });
    const names = within(steps)
      .getAllByRole('listitem')
      .map((item) => item.querySelector('.title')?.textContent);
    expect(names).toEqual([
      'Find the Hub',
      'Wi-Fi',
      'Open the Hub',
      'Back up the original firmware',
      'Linux 6.18 system',
      'Install Harmony-NG',
      'Check the Hub',
    ]);
  });

  it('asks a question relayed from a tool, by its kind', async () => {
    const ipc = mockBackend(TOOL_CONFIRM);
    await startInstall();
    const sheet = await screen.findByRole('dialog', { name: 'Back up the original firmware' });
    expect(within(sheet).getByText(/A backup of this Hub exists/)).toBeInTheDocument();
    await userEvent.click(within(sheet).getByRole('button', { name: 'No' }));
    expect(ipc.replies).toEqual([{ id: 'tool_confirm', value: false }]);
    expect(
      await screen.findByRole('heading', { name: 'Harmony-NG is installed' }),
    ).toBeInTheDocument();
  });

  it('asks for the fallback Wi-Fi password and never shows it', async () => {
    const ipc = mockBackend(FALLBACK_WIFI);
    await startInstall();
    await userEvent.type(
      await screen.findByLabelText('Fallback Wi-Fi network name'),
      'Guest{Enter}',
    );
    const password = await screen.findByLabelText('Fallback Wi-Fi password');
    expect(password).toHaveAttribute('type', 'password');
    await userEvent.type(password, 's3cret!{Enter}');
    await screen.findByRole('heading', { name: 'Harmony-NG is installed' });
    expect(ipc.replies.at(-1)).toEqual({ id: 'fallback_wifi_password', value: 's3cret!' });
    expect(screen.getByRole('log', { name: 'Debug log' })).toHaveTextContent(
      'password of 7 characters',
    );
    expect(document.body).not.toHaveTextContent('s3cret!');
  });

  it('shows an error code it does not know with its message and hint', async () => {
    mockBackend(NO_SSH_CLIENT);
    await startInstall();
    expect(await screen.findByRole('heading', { name: 'The install stopped' })).toBeInTheDocument();
    expect(screen.getByText('At the step Find the Hub')).toBeInTheDocument();
    expect(await screen.findByText('This computer has no SSH client.')).toHaveAttribute(
      'role',
      'alert',
    );
    expect(screen.getByText('Install OpenSSH, then run the install again.')).toBeInTheDocument();
    expect(screen.getByRole('log', { name: 'Debug log' })).toHaveTextContent(
      'ssh: command not found',
    );
  });

  it('asks before closing a prompt sheet while the Hub is being written', async () => {
    const ipc = mockBackend(ICONS_DURING_DEPLOY);
    await startInstall();
    const sheet = await screen.findByRole('dialog', { name: 'Install Harmony-NG' });
    await userEvent.click(within(sheet).getByRole('button', { name: 'Cancel' }));
    const dialog = await screen.findByRole('alertdialog', { name: 'Stop the install?' });
    expect(ipc.replies).toEqual([]);
    await userEvent.click(within(dialog).getByRole('button', { name: 'Stop' }));
    expect(ipc.replies).toEqual([{ id: 'icons', cancel: true }]);
    expect(commands(ipc, 'cancel')).toHaveLength(0);
  });

  it('cancels at the Wi-Fi prompt and offers to start again', async () => {
    const ipc = mockBackend(OK);
    await startInstall();
    const method = await screen.findByRole('dialog', { name: 'Find the Hub' });
    await userEvent.click(within(method).getByRole('button', { name: 'Continue' }));
    await screen.findByRole('dialog', { name: 'Wi-Fi' });
    await userEvent.keyboard('{Escape}');

    expect(ipc.replies.at(-1)).toEqual({ id: 'wifi_setup', cancel: true });
    expect(await screen.findByText('The install was stopped.')).toBeInTheDocument();
    // Stopped before the Hub's address was known: no promise of skipped steps.
    expect(screen.queryByText(/already has are skipped/)).not.toBeInTheDocument();
    // What the installer said when it stopped is shown too.
    expect(await screen.findByText('Cancelled: nothing more was done.')).toBeInTheDocument();
    expect(screen.getByText('Run the install again.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Start' })).toBeEnabled();
  });

  it('asks before stopping while the Hub is written, from Cancel or from closing the window', async () => {
    const ipc = mockBackend(RESUME);
    await startInstall();
    await screen.findByText('60%');

    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    const dialog = await screen.findByRole('alertdialog', { name: 'Stop the install?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Keep installing' }));
    expect(commands(ipc, 'cancel')).toHaveLength(0);

    await emit('close-requested');
    await tick();
    const closing = await screen.findByRole('alertdialog', { name: 'Stop the install?' });
    await userEvent.click(within(closing).getByRole('button', { name: 'Stop' }));
    expect(commands(ipc, 'quit')).toHaveLength(1);
    expect(commands(ipc, 'cancel')).toHaveLength(0);
  });

  it('says on Windows that a stop ends the step being written at once', async () => {
    const ipc = mockBackend(RESUME);
    ipc.setup = { ...READY, stop_mode: 'kill' };
    await startInstall();
    await screen.findByText('60%');
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    const dialog = await screen.findByRole('alertdialog', { name: 'Stop the install?' });
    expect(dialog).toHaveTextContent(/On Windows, stopping ends the running step at once/);
    // install_kernel6.py is never killed: the dialog must not suggest it.
    expect(dialog).toHaveTextContent(/Linux 6.18 system is never cut short/);
    await userEvent.click(within(dialog).getByRole('button', { name: 'Stop' }));
    expect(commands(ipc, 'cancel')).toHaveLength(1);
  });

  it('stops only after the system is written, and says so before', async () => {
    const ipc = mockBackend([
      [
        stepOut('detect', 'done', 'Harmony Hub found (LAN)'),
        ev({
          type: 'step',
          id: 'kernel6',
          status: 'progress',
          message: 'Do not unplug',
          uncut: true,
        }),
      ],
    ]);
    ipc.setup = { ...READY, stop_mode: 'kill' };
    await startInstall();
    await screen.findByText(/This part is never cut short/);
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    const dialog = await screen.findByRole('alertdialog', { name: 'Stop the install?' });
    expect(dialog).toHaveTextContent(/stops only once this part has ended/);
    await userEvent.click(within(dialog).getByRole('button', { name: 'Stop after this part' }));
    expect(commands(ipc, 'cancel')).toHaveLength(1);
  });

  it('stops from a prompt sheet without asking', async () => {
    const ipc = mockBackend(OK);
    await startInstall();
    const sheet = await screen.findByRole('dialog', { name: 'Find the Hub' });
    // The sheet covers the run's Cancel button; its own Cancel cancels the prompt, which stops
    // the run cleanly.
    await userEvent.click(within(sheet).getByRole('button', { name: 'Cancel' }));
    expect(ipc.replies.at(-1)).toEqual({ id: 'method', cancel: true });
    expect(await screen.findByText('The install was stopped.')).toBeInTheDocument();
    // Stopped before the Hub's address was known: no promise of skipped steps.
    expect(screen.queryByText(/already has are skipped/)).not.toBeInTheDocument();
    expect(screen.queryByRole('alertdialog')).not.toBeInTheDocument();
  });

  it('installs a remote once the Hub is done, then another', async () => {
    const ipc = mockBackend([[ev({ type: 'result', status: 'ok' })]], REMOTE_OK, REMOTE_OK);
    await startInstall();
    await userEvent.click(await screen.findByRole('button', { name: 'Install a remote' }));
    expect(await screen.findByRole('heading', { name: 'Plug in the remote' })).toHaveFocus();
    await userEvent.click(screen.getByRole('button', { name: 'Install on this remote' }));
    expect(commands(ipc, 'start').at(-1)).toEqual(
      expect.objectContaining({
        script: READY.script,
        options: { device: 'remote', skipBackup: false },
      }),
    );
    // The remote's steps, by the remote's names: no Wi-Fi.
    const steps = within(await screen.findByRole('list', { name: 'Install steps' }));
    expect(steps.getAllByRole('listitem')).toHaveLength(7);
    expect(steps.getByText('USB network')).toBeInTheDocument();
    expect(steps.getByText('Find the remote')).toBeInTheDocument();
    expect(steps.queryByText('Wi-Fi')).not.toBeInTheDocument();
    const sheet = await screen.findByRole('dialog', { name: 'Linux 6.18 system' });
    await userEvent.click(within(sheet).getByRole('button', { name: 'Yes' }));
    expect(ipc.replies.at(-1)).toEqual({ id: 'switch', value: true });
    expect(await screen.findByRole('heading', { name: 'Remote ready' })).toHaveFocus();
    expect(screen.queryByRole('button', { name: 'Open the web UI' })).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Another remote' }));
    await userEvent.click(await screen.findByRole('button', { name: 'Install on this remote' }));
    expect(commands(ipc, 'start')).toHaveLength(3);
  });

  it('opens the remotes from the start screen; a stopped remote goes back there', async () => {
    mockBackend(REMOTE_OK);
    render(App);
    await userEvent.click(await screen.findByRole('button', { name: 'Install a remote' }));
    // No run yet: no empty debug log beside what to plug in.
    expect(screen.queryByRole('log', { name: 'Debug log' })).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Install on this remote' }));
    const sheet = await screen.findByRole('dialog', { name: 'Linux 6.18 system' });
    await userEvent.click(within(sheet).getByRole('button', { name: 'Cancel' }));
    // The remote is being written (kernel6 runs): asked first, in the remote's words.
    const stop = await screen.findByRole('alertdialog', { name: 'Stop the install?' });
    expect(stop).toHaveTextContent('The remote is being written.');
    await userEvent.click(within(stop).getByRole('button', { name: 'Stop' }));
    expect(await screen.findByText('The install of the remote was stopped.')).toBeInTheDocument();
    expect(screen.getByRole('log', { name: 'Debug log' })).toBeInTheDocument();
    expect(screen.getByRole('heading', { name: 'Plug in the remote' })).toHaveFocus();
    await userEvent.click(screen.getByRole('button', { name: 'Back' }));
    expect(
      await screen.findByRole('heading', { name: 'What do you want to install?' }),
    ).toHaveFocus();
  });
});
