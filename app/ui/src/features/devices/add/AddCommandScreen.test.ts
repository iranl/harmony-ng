import { fireEvent, cleanup, render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { createRouter } from '../../../lib/router/router.svelte';
import { CommandsPartlySaved } from '../../../lib/services/commands';
import { HubError } from '../../../lib/services/http';
import type { BtStatusEvent, Device, HubAck } from '../../../lib/services/types';
import { btRefusedFixture, btSocket } from '../../../test/fixtures/btAck';
import { learnedCodeFixture } from '../../../test/fixtures/ir';
import { HarmonyArchive } from '../../../lib/services/harmony-archive';
import { CommunityIr } from '../../../lib/services/community-ir';
import { parseIrFile } from '../../../lib/services/ir-files';
import { lgPowerPronto } from '../../../test/fixtures/pastedCodes';
import { rawFromSignedTimings } from '../../../lib/services/ir-codes';
import {
  flipperFixture,
  flipperTreeFixture,
  irdbCsvFixture,
  irdbIndexFixture,
  smartIrAcFixture,
  smartIrDocFixture,
} from '../../../test/fixtures/communityIr';
import {
  archiveCodesetFixture,
  archiveDeviceFixture,
  archiveIndexFixture,
  archiveModelsFixture,
} from '../../../test/fixtures/harmonyArchive';
import { btScriptCodeFixture, btScriptFramesFixture } from '../../../test/fixtures/btScript';
import { BtMacroRun } from '../tools/bt-macro.svelte';
import { btStatusFixture } from '../../../test/fixtures/btStatus';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import { cataloguePlugin, pluginsFixture } from '../../../test/fixtures/plugins';
import { mqttStatusFixture, mqttTestPulseFixture } from '../../../test/fixtures/mqttStatus';
import { devicesTab } from '../../../test/harness/devices-tab.svelte';
import AddCommandHost from '../../../test/harness/AddCommandHost.svelte';
import { mockHubHttp } from '../../../test/mock-hub-http';

const plug: Device = {
  id: '3010',
  name: 'Plug',
  type: 'MQTT',
  mqttEnabled: true,
  commands: [{ name: 'PowerToggle', keyCode: 'G:MQTT:PowerToggle' }],
};
const lights: Device = {
  id: '3030',
  name: 'Lights',
  type: 'HTTP',
  netHost: 'hue.lan',
  netTls: true,
  netTlsVerify: 'pin',
  httpAuthType: 'bearer',
  hasHttpToken: true,
  commands: [{ name: 'Off', keyCode: 'HTTP:Off', httpMethod: 'PUT', httpPath: '/off' }],
};
const avr: Device = {
  id: '3040',
  name: 'Receiver',
  type: 'Combined',
  transports: ['tcp', 'ir'],
  tcp: { netHost: 'avr.lan', netPort: 23 },
  commands: [],
};
const samsung: Device = {
  id: '3050',
  name: 'Samsung',
  type: 'plugin:samsung-tv',
  plugin: 'samsung-tv',
  config: { hdmi_via_ir: true },
  commands: [{ name: 'Home', keyCode: 'PLUGIN:samsung-tv:KEY_HOME' }],
};
const den: Device = {
  id: '3020',
  name: 'Den',
  type: 'Combined',
  transports: ['ir', 'bt', 'mqtt'],
  bdaddr: '11:22:33:44:55:66',
  commands: [{ name: 'Home', transport: 'bt', keyCode: 'HID:0C:0223' }],
};

/** The Harmony archive's files, served by path; a request for any other fails. */
const archiveFiles: Record<string, unknown> = {
  'index.json': archiveIndexFixture,
  'devices/Sony/index.json': archiveModelsFixture,
  'devices/Sony/kdl-32bx328.json': archiveDeviceFixture,
  'codesets/a0/a02716b93841c0d3.json': archiveCodesetFixture,
};
const download = vi.fn(async (url: string | URL | Request) => {
  const path = String(url).replace(/^.*logitech-harmony-ir-archive@main\//, '');
  return path in archiveFiles
    ? Response.json(archiveFiles[path])
    : new Response('', { status: 404 });
});

/** The community databases' files, served by the end of their address. */
const communityFiles: [string, () => Response][] = [
  ['/git/trees/main?recursive=1', () => Response.json(flipperTreeFixture)],
  ['/Samsung_BN59-01315J.ir', () => new Response(flipperFixture)],
  ['/irdb@master/codes/index', () => new Response(irdbIndexFixture)],
  ['/irdb@master/codes/LG/TV/4,-1.csv', () => new Response(irdbCsvFixture)],
  ['/SmartIR@master/docs/CLIMATE.md', () => new Response(smartIrDocFixture)],
  ['.md', () => new Response('')],
  ['/codes/climate/1000.json', () => new Response(smartIrAcFixture)],
  ['/codes/climate/1020.json', () => new Response(bigAcFile())],
];

/** An air conditioner with more codes than a remote takes: 2 fan speeds of 140 temperatures. */
function bigAcFile(): string {
  const temps = (offset: number) =>
    Object.fromEntries(
      Array.from({ length: 140 }, (_, n) => [
        String(16 + n / 10),
        [9000, -4500, 560, -560, 600 + offset + n],
      ]),
    );
  return JSON.stringify({
    supportedController: 'Broadlink',
    commandsEncoding: 'Raw',
    operationModes: ['cool'],
    commands: { off: [9000, -4500, 560, -560, 560], cool: { low: temps(0), high: temps(500) } },
  });
}
const communityDownload = vi.fn(async (url: string | URL | Request) => {
  const served = communityFiles.find(([end]) => decodeURI(String(url)).endsWith(end));
  return served ? served[1]() : new Response('', { status: 404 });
});

/**
 * The screen on a Hub that stores the commands saved (docs/API.md 3.5) and gives them back on the
 * next read, and keeps a device's token while its address stays (3.9); `post` answers every call
 * but the command save.
 */
function renderScreen(
  id: string,
  transport: string,
  post: (path: string, body: unknown) => Promise<unknown> = async () => mqttTestPulseFixture,
  get: () => Promise<unknown> = async () => ({
    ...pluginsFixture,
    plugins: [...pluginsFixture.plugins, cataloguePlugin],
  }),
  { btStatus = btStatusFixture as BtStatusEvent | null, extra = [] as Device[] } = {},
) {
  const devices: Device[] = [
    ...inventoryFixture.devices,
    plug,
    lights,
    avr,
    samsung,
    den,
    ...extra,
  ].map((device) => ({
    ...device,
  }));
  const tab = devicesTab(devices);
  tab.inventoryHttp.get.mockImplementation(async () => ({
    devices: devices.map((device) => ({ ...device })),
  }));
  const http = mockHubHttp(
    get,
    async (path: string, body: Record<string, string>): Promise<unknown> => {
      if (path === '/api/device-save') keepToken(devices, body);
      if (path !== '/api/command-save') return post(path, body);
      const { deviceId, name, raw, transport: own } = body;
      const device = devices.find((each) => each.id === deviceId)!;
      device.commands = [...device.commands, { name, keyCode: raw, raw, transport: own }];
      return { ok: true, commandId: 'c_9' };
    },
  );
  const hub = { ...btSocket(undefined, btStatus), mqttStatus: mqttStatusFixture };
  window.history.replaceState(null, '', `#/devices/${id}/commands/add/${transport}`);
  const router = createRouter();
  const props = {
    params: { id, transport },
    inventory: tab.inventory,
    hub,
    http,
    router,
    archive: new HarmonyArchive(download as typeof fetch),
    community: new CommunityIr(communityDownload as typeof fetch),
  };
  const view = render(AddCommandHost, props);
  /** What the shell does when the address names another transport. */
  const showTransport = (next: string) => view.rerender({ params: { id, transport: next } });
  const showView = (next: string) => view.rerender({ params: { id, transport, view: next } });
  return { ...tab, http, hub, router, showTransport, showView };
}

/** A device saved as the Hub does it: its token dropped on another address, kept when not typed. */
function keepToken(devices: Device[], body: Record<string, unknown>): void {
  const device = devices.find((each) => each.id === body['deviceId']);
  if (!device) return;
  const moved = (['netHost', 'netPort', 'netTls'] as const).some(
    (key) => key in body && body[key] !== (device[key] ?? (key === 'netPort' ? 0 : undefined)),
  );
  const { httpToken, ...fields } = body;
  delete fields['deviceId'];
  Object.assign(device, fields, {
    hasHttpToken: Boolean(httpToken) || (!moved && device.hasHttpToken),
  });
}

const status = () => screen.getByRole('status');
const NOT_FOUND = 'This device is not on the Hub.';

afterEach(() => {
  vi.restoreAllMocks();
  window.history.replaceState(null, '', '#/');
});

describe('AddCommandScreen', () => {
  it('opens on the infrared creator its address names, and Done leaves', async () => {
    const { router, showView } = renderScreen('2001', 'ir');
    const back = vi.spyOn(router, 'back').mockReturnValue();
    await showView('paste');
    expect(await screen.findByRole('tab', { name: 'Paste code' })).toHaveAttribute(
      'aria-selected',
      'true',
    );

    await userEvent.click(screen.getByRole('tab', { name: 'Learn' }));
    expect(screen.getByRole('tab', { name: 'Learn' })).toHaveAttribute('aria-selected', 'true');
    await userEvent.click(screen.getByRole('button', { name: 'Done' }));
    expect(back).toHaveBeenCalledWith('/devices/2001/commands');
  });

  it('keeps the app snackbar above its Done bar', async () => {
    vi.spyOn(HTMLElement.prototype, 'offsetHeight', 'get').mockReturnValue(72);
    renderScreen('2001', 'ir');
    await screen.findByRole('button', { name: 'Done' });

    expect(appSnackbar().clearance).toBe(72);
  });

  describe('learning', () => {
    it('learns a press, shows its code and what it is, tests and saves it', async () => {
      const { http } = renderScreen('2001', 'ir', async (path) =>
        path === '/api/capture' ? learnedCodeFixture : { ok: true, port: 7 },
      );
      await userEvent.click(await screen.findByRole('button', { name: 'Learn' }));
      expect(http.post).toHaveBeenCalledWith('/api/capture', { timeout: 10 }, { timeoutMs: 20000 });
      expect(status()).toHaveTextContent('Learned: 1 frame, 24 ms at 38.0 kHz.');
      expect(screen.getByLabelText('Learned code')).toHaveTextContent(learnedCodeFixture.raw);

      await userEvent.click(screen.getByRole('button', { name: 'Test' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/ir-test-learned', {
        deviceId: '2001',
        keycode: learnedCodeFixture.raw,
      });
      expect(status()).toHaveTextContent('Code sent.');

      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveAccessibleDescription(
        'Enter a command name.',
      );
      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'Input HDMI 2');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/command-save', {
        deviceId: '2001',
        name: 'Input HDMI 2',
        raw: learnedCodeFixture.raw,
      });
      await waitFor(() => expect(screen.queryByLabelText('Learned code')).toBeNull());
      expect(screen.getByRole('button', { name: 'Learn' })).toBeVisible();
    });

    const necPress =
      'F9470P2328S1194' +
      [...'00100000110111110001000011101111']
        .map((bit) => (bit === '1' ? 'P230S69A' : 'P230S230'))
        .join('') +
      'P230S9C40';
    const necCode = 'G:Toshiba 32 Bit:(0x20DF10EF)(Repeat)():3';
    const learnFormat = async (raw: string) => {
      const screenOf = renderScreen('2001', 'ir', async (path) =>
        path === '/api/capture' ? { ...learnedCodeFixture, raw } : { ok: true, port: 7 },
      );
      expect(screen.queryByLabelText('Format')).toBeNull();
      await userEvent.click(await screen.findByRole('button', { name: 'Learn' }));
      await screen.findByLabelText('Format');
      return screenOf;
    };
    const saveAs = async (name: string) => {
      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), name);
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
    };

    it('shows the NEC value of a press, and saves the press itself on Automatic', async () => {
      const { http } = await learnFormat(necPress);
      expect(screen.getByLabelText('NEC hex')).toHaveValue('20DF10EF');
      expect(screen.getByLabelText('Harmony keycode')).toHaveValue(necCode);
      await saveAs('Cinema');
      const fields = { deviceId: '2001', name: 'Cinema', raw: necPress };
      expect(http.post).toHaveBeenLastCalledWith('/api/command-save', fields);
      await waitFor(() => expect(screen.queryByLabelText('Format')).toBeNull());
    });

    it('tests and saves a learned NEC press as the keycode an import gives', async () => {
      const { http } = await learnFormat(necPress);
      await userEvent.selectOptions(screen.getByLabelText('Format'), 'nec');
      await userEvent.click(screen.getByRole('button', { name: 'Test' }));
      const tested = { deviceId: '2001', keycode: necCode };
      expect(http.post).toHaveBeenLastCalledWith('/api/ir-test-learned', tested);
      expect(screen.getByLabelText('Learned code')).toHaveTextContent(necPress);
      await saveAs('Cinema');
      const fields = { deviceId: '2001', name: 'Cinema', raw: necCode };
      expect(http.post).toHaveBeenLastCalledWith('/api/command-save', fields);
    });

    it('says when the press is not NEC, and offers only a code of the chosen format', async () => {
      await learnFormat(learnedCodeFixture.raw);
      const notNec = 'Not an NEC code: use Automatic or Raw timings.';
      expect(screen.queryByText(notNec)).toBeNull();
      await userEvent.selectOptions(screen.getByLabelText('Format'), 'nec');
      expect(screen.getByText(notNec)).toBeVisible();
      expect(screen.queryByRole('button', { name: 'Test' })).toBeNull();
      await userEvent.selectOptions(screen.getByLabelText('Format'), 'keycode');
      await userEvent.type(screen.getByLabelText('Harmony keycode'), 'volume up');
      expect(screen.queryByRole('button', { name: 'Save' })).toBeNull();
      await userEvent.selectOptions(screen.getByLabelText('Format'), 'raw');
      expect(screen.getByRole('button', { name: 'Save' })).toBeVisible();
      await userEvent.clear(screen.getByLabelText('Raw timings'));
      await userEvent.type(screen.getByLabelText('Raw timings'), 'volume up');
      expect(screen.queryByRole('button', { name: 'Save' })).toBeNull();
    });

    it('says what to do when no press came, and when another learn runs', async () => {
      let answer = 408;
      renderScreen('2001', 'ir', async () => {
        throw new HubError('http', 'Timeout', { status: answer });
      });
      await userEvent.click(await screen.findByRole('button', { name: 'Learn' }));
      expect(status()).toHaveTextContent(
        'No press came in 10 s: hold the remote closer and tap the key once.',
      );
      answer = 409;
      await userEvent.click(screen.getByRole('button', { name: 'Learn' }));
      expect(status()).toHaveTextContent('Another learn is running on the Hub.');
      answer = 500;
      await userEvent.click(screen.getByRole('button', { name: 'Learn' }));
      expect(status()).toHaveTextContent('Timeout');
    });

    it('saves a learned code over a combined device’s infrared', async () => {
      const { http } = renderScreen('3020', 'ir', async () => learnedCodeFixture);
      await userEvent.click(await screen.findByRole('button', { name: 'Learn' }));
      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'Mute');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/command-save', {
        deviceId: '3020',
        name: 'Mute',
        raw: learnedCodeFixture.raw,
        transport: 'ir',
      });
    });
  });

  describe('pasting a code', () => {
    it('blasts a pasted code, then saves it under a name the slot does not have', async () => {
      const { http } = renderScreen('2001', 'ir', async () => ({ ok: true }));
      await userEvent.click(await screen.findByRole('tab', { name: 'Paste code' }));
      const code = screen.getByRole('textbox', { name: 'Code' });

      await userEvent.click(screen.getByRole('button', { name: 'Test' }));
      expect(code).toHaveAccessibleDescription('Paste a code first.');
      await userEvent.type(code, 'hello');
      expect(code).toHaveAccessibleDescription(
        'The Hub cannot send this: paste Pronto hex, a raw code, a G: keycode or timings.',
      );
      expect(http.post).not.toHaveBeenCalled();

      // Timings go out as the raw code shown.
      await userEvent.clear(code);
      await userEvent.type(code, '9000 -4500 560 -560');
      const raw = rawFromSignedTimings([9000, -4500, 560, -560]);
      expect(screen.getByLabelText('Sent as')).toHaveTextContent(raw);
      await userEvent.click(screen.getByRole('button', { name: 'Test' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/ir-send', { pronto: raw, port: 7 });

      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'poweron');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveAccessibleDescription(
        'Another command of this device has this name.',
      );
      await userEvent.clear(screen.getByRole('textbox', { name: 'Command name' }));
      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'Discrete On');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/command-save', {
        deviceId: '2001',
        name: 'Discrete On',
        raw,
      });
      await waitFor(() => expect(code).toHaveValue(''));
      expect(screen.queryByLabelText('Sent as')).toBeNull();
    });

    it('sends Pronto hex as it is, with no copy shown', async () => {
      const { http } = renderScreen('2001', 'ir', async () => ({ ok: true }));
      await userEvent.click(await screen.findByRole('tab', { name: 'Paste code' }));
      await userEvent.type(
        screen.getByRole('textbox', { name: 'Code' }),
        '0000 006D 0002 0000 0157 00AC 0015 0689',
      );
      expect(screen.queryByLabelText('Sent as')).toBeNull();
      await userEvent.click(screen.getByRole('button', { name: 'Test' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/ir-send', {
        pronto: '0000 006D 0002 0000 0157 00AC 0015 0689',
        port: 7,
      });
    });
  });

  describe('pasting a list of commands', () => {
    /** Opens the list form and previews the text. */
    async function preview(text: string): Promise<HTMLElement> {
      await userEvent.click(await screen.findByRole('tab', { name: 'Paste code' }));
      await userEvent.selectOptions(
        screen.getByRole('combobox', { name: 'What to paste' }),
        'A list of commands',
      );
      const field = screen.getByRole('textbox', { name: 'Commands, one per line' });
      await fireEvent.input(field, { target: { value: text } });
      await userEvent.click(screen.getByRole('button', { name: 'Preview' }));
      return field;
    }
    const rows = () =>
      within(screen.getByRole('list', { name: 'Commands of the pasted list' }))
        .getAllByRole('listitem')
        .map((row) => row.textContent?.replace(/\s+/g, ' ').trim());

    it('previews each line, and imports the ones picked only once asked', async () => {
      const { http } = renderScreen('2001', 'ir', async () => ({ ok: true, count: 1 }));
      const field = await preview(
        `Discrete On: ${lgPowerPronto}\nPowerOn 0x20DF906F\nMute 0x20DF906F\nnothing here`,
      );
      expect(rows()).toEqual([
        'Discrete On Pronto hex',
        'PowerOn NEC · Harmony keycode · The device has another code under this name: tick it to replace that code. Added',
        'Mute NEC · Harmony keycode',
        'Line 4 nothing here · No code the app can read on this line. Skipped',
      ]);
      expect(screen.getByText('3 of these 4 commands can be imported.')).toBeVisible();
      expect(screen.getByRole('checkbox', { name: 'PowerOn' })).not.toBeChecked();
      expect(screen.getByRole('checkbox', { name: 'Line 4' })).toBeDisabled();
      expect(http.post).not.toHaveBeenCalled();

      await userEvent.click(screen.getByRole('checkbox', { name: 'Mute' }));
      await userEvent.click(screen.getByRole('button', { name: 'Import selected (1)' }));
      expect(http.post).toHaveBeenCalledExactlyOnceWith('/api/commands-batch', {
        deviceId: '2001',
        commands: [{ name: 'Discrete On', raw: lgPowerPronto }],
      });
      await waitFor(() => expect(status()).toHaveTextContent('1 command added.'));

      // The preview is of the text it was read from.
      await userEvent.type(field, 'x');
      expect(screen.queryByRole('list', { name: 'Commands of the pasted list' })).toBeNull();
    });

    it('asks for a list when there is none', async () => {
      renderScreen('2001', 'ir');
      const field = await preview('\n# only a comment');
      expect(field).toHaveAccessibleDescription('Paste a code first.');
      expect(screen.queryByRole('list', { name: 'Commands of the pasted list' })).toBeNull();
    });

    it('picks what fits on the device, and says why the rest is not picked', async () => {
      const full: Device = {
        id: '3098',
        name: 'Full',
        type: 'IR',
        commands: [
          { name: 'Same', keyCode: 'G:Toshiba 32 Bit:(0x00000001)(Repeat)():3' },
          ...Array.from({ length: 252 }, (_, n) => ({ name: `C${n}`, keyCode: 'x' })),
        ],
      };
      renderScreen('3098', 'ir', undefined, undefined, { extra: [full] });
      await preview('Other 0x00000001\nA 0x00000002\nB 0x00000003\nC 0x00000004');
      const limit = 'Over the limit: a remote takes at most 255 commands of a device.';
      expect(rows()).toEqual([
        'Other NEC · Harmony keycode · The device has this code already, as Same. Added',
        'A NEC · Harmony keycode',
        'B NEC · Harmony keycode',
        `C NEC · Harmony keycode · ${limit}`,
      ]);
      expect(screen.getByRole('button', { name: 'Import selected (2)' })).toBeEnabled();

      await userEvent.click(screen.getByRole('checkbox', { name: 'C' }));
      expect(screen.getByRole('button', { name: 'Import selected (3)' })).toBeDisabled();
      expect(screen.getByRole('alert')).toHaveTextContent('it would have 256');
      await userEvent.click(screen.getByRole('checkbox', { name: 'A' }));
      expect(screen.getByRole('button', { name: 'Import selected (2)' })).toBeEnabled();
      expect(rows()[1]).toBe(`A NEC · Harmony keycode · ${limit}`);
    });

    it('still replaces a code on a device over the limit', async () => {
      const over: Device = {
        id: '3097',
        name: 'Over',
        type: 'IR',
        commands: Array.from({ length: 260 }, (_, n) => ({ name: `C${n}`, keyCode: 'x' })),
      };
      renderScreen('3097', 'ir', undefined, undefined, { extra: [over] });
      await preview('C1 0x00000001\nNew 0x00000002');
      expect(screen.getByRole('checkbox', { name: 'New' })).not.toBeChecked();
      await userEvent.click(screen.getByRole('checkbox', { name: 'C1' }));
      expect(screen.getByRole('button', { name: 'Import selected (1)' })).toBeEnabled();
    });
  });

  describe('Community databases', () => {
    async function openTab(): Promise<void> {
      await userEvent.click(await screen.findByRole('tab', { name: 'Community databases' }));
    }

    /** Opens a SmartIR climate file of the doc fixture: `Toyotomi` (1000) or `Panasonic` (1020). */
    async function openSmartIr(brand: string): Promise<void> {
      await openTab();
      await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Database' }), 'smartir');
      await userEvent.type(screen.getByRole('searchbox', { name: 'Brand, model or file' }), brand);
      await userEvent.click(screen.getByRole('button', { name: 'Search' }));
      const [file] = await within(await screen.findByRole('list', { name: 'Files' })).findAllByRole(
        'button',
      );
      await userEvent.click(file);
      await screen.findByRole('list', { name: /^Commands of / });
    }

    const checked = () =>
      within(screen.getByRole('list', { name: /^Commands of / }))
        .getAllByRole('checkbox')
        .filter((box) => (box as HTMLInputElement).checked)
        .map((box) => box.getAttribute('aria-label'));

    it('picks an air conditioner’s codes by mode, fan speed, swing and temperature', async () => {
      renderScreen('2001', 'ir');
      await openSmartIr('toyotomi');
      const modes = screen.getByRole('group', { name: 'Modes' });
      expect(
        within(modes)
          .getAllByRole('button')
          .map((chip) => chip.textContent?.trim()),
      ).toEqual(['cool', 'heat', 'fan only']);
      expect(screen.getByRole('button', { name: 'Import selected (7)' })).toBeEnabled();

      await userEvent.click(within(modes).getByRole('button', { name: 'cool' }));
      expect(checked()).toEqual(['Off', 'Heat Low On 24', 'Heat Low On 30', 'Fan only High']);

      const max = screen.getByRole('spinbutton', { name: 'Highest temperature' });
      await userEvent.clear(max);
      await userEvent.type(max, '25');
      await userEvent.tab();
      expect(checked()).toEqual(['Off', 'Heat Low On 24', 'Fan only High']);

      await userEvent.click(
        within(screen.getByRole('group', { name: 'Swing' })).getByRole('button', { name: 'on' }),
      );
      expect(checked()).toEqual(['Off', 'Fan only High']);
    });

    it('starts with no mode for a file larger than a remote takes, and keeps an import within it', async () => {
      renderScreen('2001', 'ir');
      await openSmartIr('panasonic');
      expect(
        screen.getByText(
          'This file has more codes than a remote takes (255 for a device): pick the modes to import first.',
        ),
      ).toBeVisible();
      expect(checked()).toEqual(['Off']);

      await userEvent.click(
        within(screen.getByRole('group', { name: 'Modes' })).getByRole('button', { name: 'cool' }),
      );
      // The TV has 3 commands already.
      expect(
        screen.getByText(
          'A remote takes at most 255 commands of a device; after this import it would have 284. Pick fewer.',
        ),
      ).toBeVisible();
      expect(screen.getByRole('button', { name: 'Import selected (281)' })).toBeDisabled();

      await userEvent.click(
        within(screen.getByRole('group', { name: 'Fan speeds' })).getByRole('button', {
          name: 'high',
        }),
      );
      expect(screen.getByRole('button', { name: 'Import selected (141)' })).toBeEnabled();
    });

    it('counts the commands the device has already, less the ones the import replaces', async () => {
      const full: Device = {
        id: '3099',
        name: 'Big AC',
        type: 'IR',
        commands: Array.from({ length: 120 }, (_, n) => ({ name: `C${n}`, keyCode: 'x' })),
      };
      renderScreen('3099', 'ir', undefined, undefined, { extra: [full] });
      await openSmartIr('panasonic');
      await userEvent.click(
        within(screen.getByRole('group', { name: 'Modes' })).getByRole('button', { name: 'cool' }),
      );
      await userEvent.click(
        within(screen.getByRole('group', { name: 'Fan speeds' })).getByRole('button', {
          name: 'high',
        }),
      );
      // 120 + 141 picks.
      expect(
        screen.getByText(
          'A remote takes at most 255 commands of a device; after this import it would have 261. Pick fewer.',
        ),
      ).toBeVisible();
      expect(screen.getByRole('button', { name: 'Import selected (141)' })).toBeDisabled();
    });

    it('takes an emptied temperature back to the file’s own limit', async () => {
      renderScreen('2001', 'ir');
      await openSmartIr('toyotomi');
      const max = screen.getByRole('spinbutton', { name: 'Highest temperature' });
      await userEvent.clear(max);
      await userEvent.type(max, '25');
      await userEvent.tab();
      expect(checked()).not.toContain('Heat Low On 30');

      await userEvent.clear(max);
      await userEvent.tab();
      expect(max).toHaveValue(30);
      expect(checked()).toContain('Heat Low On 30');
      // Emptied while already at the file's limit, it shows the limit again.
      await userEvent.clear(max);
      await userEvent.tab();
      expect(max).toHaveValue(30);
    });

    it('reads a database only on a search, and lists the files that match', async () => {
      communityDownload.mockClear();
      renderScreen('2001', 'ir');
      await openTab();
      expect(screen.getByRole('combobox', { name: 'Database' })).toHaveValue('flipper');
      expect(communityDownload).not.toHaveBeenCalled();

      await userEvent.type(screen.getByRole('searchbox', { name: 'Brand, model or file' }), 'lg');
      await userEvent.click(screen.getByRole('button', { name: 'Search' }));
      const files = await screen.findByRole('list', { name: 'Files' });
      expect(
        within(files)
          .getAllByRole('button')
          .map((row) => row.textContent),
      ).toEqual([expect.stringContaining('TVs › LG › LG_AKB75095307')]);
      expect(screen.getByText('1 file matches.')).toBeVisible();

      await userEvent.clear(screen.getByRole('searchbox', { name: 'Brand, model or file' }));
      await userEvent.type(screen.getByRole('searchbox', { name: 'Brand, model or file' }), 'zzz');
      await userEvent.click(screen.getByRole('button', { name: 'Search' }));
      expect(await screen.findByText('No file of Flipper-IRDB matches.')).toBeVisible();
      // The list of files was read once.
      expect(communityDownload).toHaveBeenCalledTimes(1);
    });

    it('says how many files match when it lists only the first hundred', async () => {
      const tree = Array.from({ length: 150 }, (_, n) => ({ path: `TVs/X/${n}.ir`, type: 'blob' }));
      communityDownload.mockImplementationOnce(async () => Response.json({ tree }));
      renderScreen('2001', 'ir');
      await openTab();
      await userEvent.type(screen.getByRole('searchbox', { name: 'Brand, model or file' }), 'tvs');
      await userEvent.click(screen.getByRole('button', { name: 'Search' }));
      expect(
        await screen.findByText('The first 100 of 150 files: add a word to narrow the search.'),
      ).toBeVisible();
      expect(
        within(screen.getByRole('list', { name: 'Files' })).getAllByRole('button'),
      ).toHaveLength(100);
    });

    it('opens a file, tests a command, and imports those the Hub can send', async () => {
      const { http } = renderScreen('2001', 'ir', async () => ({ ok: true, count: 6 }));
      await openTab();
      await userEvent.type(
        screen.getByRole('searchbox', { name: 'Brand, model or file' }),
        'samsung',
      );
      await userEvent.click(screen.getByRole('button', { name: 'Search' }));
      await userEvent.click(await screen.findByRole('button', { name: /Samsung_BN59-01315J/ }));

      const list = await screen.findByRole('list', { name: /^Commands of / });
      expect(
        within(list)
          .getAllByRole('listitem')
          .map((row) => row.textContent?.replace(/\s+/g, ' ').trim()),
      ).toEqual([
        'Power Samsung32 · Harmony keycode',
        'Input NECext · Harmony keycode',
        'Scene NECext · Harmony keycode',
        'Pure direct NECext · Harmony keycode',
        'Mute NEC · Harmony keycode',
        'Netflix Raw timings',
        'Teletext RC5 · Unknown protocol: the app cannot turn it into a code for the Hub. Skipped',
      ]);
      expect(screen.getByRole('checkbox', { name: 'Teletext' })).toBeDisabled();
      expect(screen.getByRole('checkbox', { name: 'Teletext' })).not.toBeChecked();
      expect(screen.queryByRole('button', { name: 'Send Teletext' })).toBeNull();
      expect(screen.getByText('6 of these 7 commands can be imported.')).toBeVisible();

      const commands = parseIrFile('flipper', flipperFixture);
      await userEvent.click(screen.getByRole('button', { name: 'Send Power' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/ir-send', {
        pronto: commands[0].code,
        port: 7,
      });

      await userEvent.click(screen.getByRole('button', { name: 'Import selected (6)' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/commands-batch', {
        deviceId: '2001',
        commands: commands.slice(0, 6).map(({ name, code }) => ({ name, raw: code })),
      });
      await waitFor(() => expect(status()).toHaveTextContent('6 commands added.'));
    });

    it('searches another database, and says why a file could not be read', async () => {
      renderScreen('2001', 'ir');
      await openTab();
      await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Database' }), 'irdb');
      await userEvent.click(screen.getByRole('button', { name: 'Search' }));
      await userEvent.click(await screen.findByRole('button', { name: /LG › TV/ }));
      expect(await screen.findByRole('checkbox', { name: 'SLEEP' })).toBeDisabled();
      expect(screen.getByRole('checkbox', { name: 'POWER' })).toBeChecked();

      // The list folds away once a file is open, and comes back for another one.
      expect(screen.queryByRole('list', { name: 'Files' })).toBeNull();
      expect(screen.getByRole('list', { name: 'File' })).toHaveTextContent('LG › TV › 4,-1');
      await userEvent.click(screen.getByRole('button', { name: 'Other files' }));
      expect(screen.queryByRole('list', { name: /^Commands of / })).toBeNull();
      await userEvent.click(screen.getByRole('button', { name: /Sony › TV/ }));
      await waitFor(() => expect(status()).toHaveTextContent('HTTP 404'));
      expect(screen.queryByRole('list', { name: /^Commands of / })).toBeNull();
    });
  });

  describe('Harmony archive', () => {
    async function openSony(): Promise<void> {
      await userEvent.click(await screen.findByRole('tab', { name: 'Harmony archive' }));
      expect(download).not.toHaveBeenCalled();
      await userEvent.click(screen.getByRole('button', { name: 'Search the archive' }));
      await userEvent.type(await screen.findByLabelText('Manufacturer'), 'Sony');
      await userEvent.type(await screen.findByLabelText('Model'), 'kdl-32bx328');
      await screen.findByRole('list', { name: 'Commands of kdl-32bx328' });
    }

    it('reads the archive only once asked, then shows the model’s specs and commands', async () => {
      download.mockClear();
      renderScreen('2001', 'ir');
      await openSony();
      expect(screen.getByRole('list', { name: 'Specifications' })).toHaveTextContent(
        /Power: separate On and Off\s*Inputs: HDMI 1, HDMI 2\s*Warm-up: 5 s/,
      );
      const rows = within(screen.getByRole('list', { name: 'Commands of kdl-32bx328' }));
      expect(
        rows.getAllByRole('checkbox').map((box) => (box as HTMLInputElement).checked),
        // The fixture's TV has PowerOn and PowerOff: only VolumeUp is picked.
      ).toEqual([false, false, true]);
      expect(rows.getAllByText('Power')).toHaveLength(2);
    });

    it('sends a command once, and imports those picked, saying which replace one', async () => {
      const { http } = renderScreen('2001', 'ir', async () => ({ ok: true, count: 2 }));
      await openSony();
      await userEvent.click(screen.getByRole('button', { name: 'Send VolumeUp' }));
      expect(http.post).toHaveBeenCalledWith('/api/ir-send', {
        pronto: archiveCodesetFixture.commands[2].pronto,
        port: 7,
      });

      await userEvent.click(screen.getByRole('checkbox', { name: 'VolumeUp' }));
      await userEvent.type(screen.getByRole('searchbox', { name: 'Filter commands' }), 'power');
      expect(screen.queryByRole('checkbox', { name: 'VolumeUp' })).toBeNull();
      await userEvent.click(screen.getByRole('checkbox', { name: 'PowerOn' }));
      await userEvent.click(screen.getByRole('checkbox', { name: 'PowerOff' }));
      // The TV has both: picked by hand, each says it replaces the stored code.
      const rows = within(screen.getByRole('list', { name: 'Commands of kdl-32bx328' }));
      expect(rows.getAllByText('Replaces')).toHaveLength(2);
      await userEvent.click(screen.getByRole('button', { name: 'Import selected (2)' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/commands-batch', {
        deviceId: '2001',
        commands: [
          { name: 'PowerOn', raw: archiveCodesetFixture.commands[0].pronto },
          { name: 'PowerOff', raw: 'G:Sony 12 Bit:()(0xF50)():3' },
        ],
      });
      await waitFor(() =>
        expect(status()).toHaveTextContent(
          '2 commands added. 2 of them replaced the code of a command of the same name.',
        ),
      );
      expect(screen.getByRole('button', { name: 'Import selected (0)' })).toBeDisabled();
    });

    it('unpicks the commands stored before the Hub refused the rest', async () => {
      renderScreen('2001', 'ir', async (path) => {
        if (path !== '/api/commands-batch') return { ok: true };
        throw new CommandsPartlySaved(1, new HubError('http', 'Request body too large'));
      });
      await openSony();
      await userEvent.click(screen.getByRole('checkbox', { name: 'PowerOn' }));
      await userEvent.click(screen.getByRole('checkbox', { name: 'PowerOff' }));
      await userEvent.click(screen.getByRole('button', { name: 'Import selected (3)' }));

      await waitFor(() =>
        expect(status()).toHaveTextContent(
          '1 command added, then the Hub refused the rest: Request body too large',
        ),
      );
      // PowerOn went in first: a second try sends only the others.
      expect(screen.getByRole('checkbox', { name: 'PowerOn' })).not.toBeChecked();
      expect(screen.getByRole('checkbox', { name: 'PowerOff' })).toBeChecked();
      expect(screen.getByRole('button', { name: 'Import selected (2)' })).toBeEnabled();
    });

    it('selects all only the commands shown that the device lacks', async () => {
      renderScreen('2001', 'ir');
      await openSony();
      await userEvent.click(screen.getByRole('button', { name: 'Clear' }));
      await userEvent.type(screen.getByRole('searchbox', { name: 'Filter commands' }), 'power');
      // The TV has both power commands: there is nothing to select.
      expect(screen.getByRole('button', { name: 'Select all' })).toBeDisabled();

      await userEvent.clear(screen.getByRole('searchbox', { name: 'Filter commands' }));
      await userEvent.click(screen.getByRole('button', { name: 'Select all' }));
      expect(screen.getByRole('checkbox', { name: 'VolumeUp' })).toBeChecked();
      expect(screen.getByRole('checkbox', { name: 'PowerOn' })).not.toBeChecked();
      expect(screen.getByRole('button', { name: 'Import selected (1)' })).toBeEnabled();
      expect(screen.getByRole('button', { name: 'Select all' })).toBeDisabled();
    });

    it('keeps a learned code across a visit to the archive tab', async () => {
      renderScreen('2001', 'ir', async () => learnedCodeFixture);
      await userEvent.click(await screen.findByRole('button', { name: 'Learn' }));
      await userEvent.click(screen.getByRole('tab', { name: 'Harmony archive' }));
      expect(screen.getByLabelText('Learned code')).not.toBeVisible();
      await userEvent.click(screen.getByRole('tab', { name: 'Learn' }));
      expect(screen.getByLabelText('Learned code')).toBeVisible();
      expect(screen.getByLabelText('Learned code')).toHaveTextContent(learnedCodeFixture.raw);
    });

    it('leaves out the commands the device has, and says why a read failed', async () => {
      renderScreen('2001', 'ir');
      await openSony();
      // The TV of the fixture has PowerOn and PowerOff already.
      expect(screen.getByRole('checkbox', { name: 'PowerOn' })).not.toBeChecked();
      download.mockRejectedValueOnce(new TypeError('offline'));
      await userEvent.clear(screen.getByLabelText('Model'));
      await userEvent.type(screen.getByLabelText('Model'), 'BDP-S590');
      await waitFor(() => expect(status()).toHaveTextContent(/HTTP 404|offline/));
    });
  });

  describe('Bluetooth standard keys', () => {
    it('marks the keys the device has, and filters by name or code', async () => {
      renderScreen('2002', 'bt');
      expect(await screen.findByRole('heading', { name: 'Add to Media Player' })).toBeVisible();
      expect(screen.getByRole('button', { name: 'Test PowerToggle on the host' })).toBeVisible();
      expect(screen.queryByRole('button', { name: 'Add PowerToggle' })).toBeNull();

      await userEvent.type(screen.getByRole('searchbox', { name: 'Filter keys' }), '00e9');
      expect(screen.getAllByRole('list')).toHaveLength(1);
      expect(screen.getByRole('list', { name: 'Volume' })).toHaveTextContent(/VolumeUp/);

      await userEvent.clear(screen.getByRole('searchbox', { name: 'Filter keys' }));
      await userEvent.type(screen.getByRole('searchbox', { name: 'Filter keys' }), 'zzz');
      expect(screen.getByText('No key matches “zzz”.')).toBeVisible();
    });

    it('taps a key on the device’s host, and says why the Hub refused one', async () => {
      const { hub } = renderScreen('2002', 'bt');
      await userEvent.click(
        await screen.findByRole('button', { name: 'Test VolumeUp on the host' }),
      );
      expect(hub.sendAction).toHaveBeenCalledWith('bt_key', {
        key: 'HID:0C:00E9',
        keyAction: 'tap',
        target: 'AA:BB:CC:DD:EE:FF',
      });
      expect(status()).toHaveTextContent('Key sent to the host.');

      hub.sendAction.mockResolvedValueOnce(btRefusedFixture('bt_key'));
      await userEvent.click(screen.getByRole('button', { name: 'Test Mute on the host' }));
      expect(status()).toHaveTextContent('Bluetooth stack not running');
    });

    it('says when the host is not connected, or when the Hub has not said', async () => {
      renderScreen('3020', 'bt');
      await userEvent.click(await screen.findByRole('button', { name: 'Test Back on the host' }));
      expect(status()).toHaveTextContent(
        'Key sent, but the host is not connected: the Hub connects it again and keeps only the first key.',
      );
    });

    it('says the Hub has not told whether the host is connected before its first status', async () => {
      renderScreen('2002', 'bt', undefined, undefined, { btStatus: null });
      await userEvent.click(
        await screen.findByRole('button', { name: 'Test VolumeUp on the host' }),
      );
      expect(status()).toHaveTextContent(
        'Key handed to the Hub, which has not said whether the host is connected.',
      );
    });

    it('sends to the connected host for a device whose address is all zeros', async () => {
      const zero: Device = {
        id: '3090',
        name: 'Box',
        type: 'BT',
        bdaddr: '00:00:00:00:00:00',
        commands: [],
      };
      const { hub } = renderScreen('3090', 'bt', undefined, undefined, { extra: [zero] });
      await userEvent.click(
        await screen.findByRole('button', { name: 'Test VolumeUp on the host' }),
      );
      expect(hub.sendAction).toHaveBeenCalledWith('bt_key', {
        key: 'HID:0C:00E9',
        keyAction: 'tap',
      });
      expect(status()).toHaveTextContent('Key sent to the host.');
    });

    it('adds a key, then marks it added once the list is read again', async () => {
      const { http, inventoryHttp } = renderScreen('2002', 'bt');
      await userEvent.click(await screen.findByRole('button', { name: 'Add VolumeUp' }));

      expect(http.post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '2002',
        name: 'VolumeUp',
        raw: 'HID:0C:00E9',
      });
      await waitFor(() => expect(status()).toHaveTextContent('VolumeUp added.'));
      expect(inventoryHttp.get).toHaveBeenCalledTimes(2);
      expect(screen.queryByRole('button', { name: 'Add VolumeUp' })).toBeNull();
    });

    it('keeps a key addable when the save fails', async () => {
      const { http } = renderScreen('2002', 'bt');
      http.post.mockRejectedValueOnce(new HubError('http', 'Disk full', { status: 500 }));
      const add = await screen.findByRole('button', { name: 'Add Mute' });
      await userEvent.click(add);
      expect(status()).toHaveTextContent('Disk full');
      expect(add).toBeEnabled();
    });
  });

  describe('Bluetooth custom code', () => {
    async function openCustom(id = '2002') {
      const shown = renderScreen(id, 'bt');
      await userEvent.click(await screen.findByRole('tab', { name: 'Custom code' }));
      return shown;
    }

    it('puts Ctrl, Shift, Alt and Win on the code typed, and saves the chord', async () => {
      const { http } = await openCustom();
      const code = screen.getByLabelText('HID code or script');
      await userEvent.type(code, 'T');
      expect(screen.getByRole('button', { name: 'Shift' })).toHaveAttribute('aria-pressed', 'true');
      await userEvent.click(screen.getByRole('button', { name: 'Ctrl' }));
      expect(code).toHaveValue('ctrl+shift+t');
      expect(screen.getByText('Sends Ctrl+Shift+T')).toBeInTheDocument();
      await userEvent.click(screen.getByRole('button', { name: 'Shift' }));
      expect(code).toHaveValue('ctrl+t');
      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'New tab');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      await waitFor(() =>
        expect(http.post).toHaveBeenCalledWith(
          '/api/command-save',
          expect.objectContaining({ name: 'New tab', raw: 'ctrl+t' }),
        ),
      );
    });

    it('offers no modifiers to a PlayStation 3 host', async () => {
      const ps3 = btStatusFixture.hosts.map((host) =>
        host.addr === 'AA:BB:CC:DD:EE:FF' ? { ...host, profile: 'ps3' } : host,
      );
      renderScreen('2002', 'bt', undefined, undefined, {
        btStatus: { ...btStatusFixture, hosts: ps3 } as BtStatusEvent,
      });
      await userEvent.click(await screen.findByRole('tab', { name: 'Custom code' }));
      await userEvent.type(screen.getByLabelText('HID code or script'), 't');
      expect(screen.getByRole('button', { name: 'Ctrl' })).toBeDisabled();
      expect(screen.getByText(/The host is a PlayStation 3/)).toBeInTheDocument();
    });

    it('keeps a custom command being typed across a visit to the standard keys', async () => {
      await openCustom();
      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'Subtitles');
      await userEvent.click(screen.getByRole('tab', { name: 'Standard keys' }));
      expect(screen.getByRole('textbox', { name: 'Command name', hidden: true })).not.toBeVisible();
      await userEvent.click(screen.getByRole('tab', { name: 'Custom code' }));
      expect(screen.getByRole('textbox', { name: 'Command name' })).toBeVisible();
      expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveValue('Subtitles');
    });

    it('shows what is wrong once a save is asked for, and saves a code typed', async () => {
      const { http } = await openCustom();
      const save = screen.getByRole('button', { name: 'Save' });
      await userEvent.click(save);
      expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveAccessibleDescription(
        'Enter a command name.',
      );
      expect(screen.getByLabelText('HID code or script')).toHaveAccessibleDescription(
        'Enter the command’s code.',
      );

      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'powertoggle');
      await userEvent.type(
        screen.getByLabelText('HID code or script'),
        '0000 006D 0022 0002 0157 00AC',
      );
      expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveAccessibleDescription(
        'Another command of this device has this name.',
      );
      expect(screen.getByLabelText('HID code or script')).toHaveAccessibleDescription(
        'This is not a Bluetooth code: use HID:, G:HID or PS3:.',
      );
      expect(http.post).not.toHaveBeenCalled();

      await userEvent.clear(screen.getByRole('textbox', { name: 'Command name' }));
      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'Subtitles');
      await userEvent.clear(screen.getByLabelText('HID code or script'));
      await userEvent.type(screen.getByLabelText('HID code or script'), ' HID:0C:0061 ');
      await userEvent.click(save);

      expect(http.post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '2002',
        name: 'Subtitles',
        raw: 'HID:0C:0061',
      });
      await waitFor(() =>
        expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveValue(''),
      );
      expect(status()).toHaveTextContent('Subtitles added.');
    });

    it('starts from a suggestion and tests it', async () => {
      const { hub } = await openCustom();
      await userEvent.click(screen.getByRole('button', { name: 'Search' }));
      expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveValue('Search');
      expect(screen.getByLabelText('HID code or script')).toHaveValue('HID:0C:0221');

      await userEvent.click(screen.getByRole('button', { name: 'Test' }));
      expect(hub.sendAction).toHaveBeenCalledWith('bt_key', {
        key: 'HID:0C:0221',
        keyAction: 'tap',
        target: 'AA:BB:CC:DD:EE:FF',
      });
    });

    describe('a script', () => {
      const code = () => screen.getByLabelText('HID code or script');

      async function typeScript(script: string) {
        await userEvent.clear(code());
        await userEvent.type(code(), script);
      }

      it('runs it on the device’s host a step at a time, as it would be saved', async () => {
        const { hub } = await openCustom();
        await typeScript(` ${btScriptCodeFixture} `);
        expect(code()).toHaveAccessibleDescription(
          'Test runs the script from here, a step at a time, as the macro studio does.',
        );

        await userEvent.click(screen.getByRole('button', { name: 'Test' }));
        await waitFor(() => expect(status()).toHaveTextContent('Macro finished'));
        expect(status()).not.toHaveClass('error');
        expect(
          hub.sendAction.mock.calls.map(([action, payload]) => ({ action, ...payload })),
        ).toEqual(
          btScriptFramesFixture.map((frame) => ({ ...frame, target: 'AA:BB:CC:DD:EE:FF' })),
        );
      });

      it('sends nothing of a script with a wrong step, and says which', async () => {
        const { hub, http } = await openCustom();
        await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'Wait');
        await typeScript('BT:SCRIPT:WAIT soon');
        await userEvent.click(screen.getByRole('button', { name: 'Test' }));
        expect(code()).toHaveAccessibleDescription('Line 1: WAIT takes 0 to 10000 milliseconds.');
        await userEvent.click(screen.getByRole('button', { name: 'Save' }));
        expect(hub.sendAction).not.toHaveBeenCalled();
        expect(http.post).not.toHaveBeenCalled();

        await typeScript('BT:SCRIPT:WAIT 10');
        expect(code()).toHaveAccessibleDescription(
          'Test runs the script from here, a step at a time, as the macro studio does.',
        );
      });

      it.each([
        [
          'is not connected',
          btStatusFixture.hosts,
          'Step 1 not sent: Den is not connected: the Hub would type nothing of this macro. Connect it first.',
        ],
        [
          'has no host paired',
          [],
          'Step 1 not sent: No paired host: pair one in Settings, Bluetooth, to type on it.',
        ],
      ])('sends nothing when the Hub says it %s', async (_case, hosts, said) => {
        const { hub } = renderScreen('3020', 'bt', undefined, undefined, {
          btStatus: { ...btStatusFixture, host: null, hosts },
        });
        await userEvent.click(await screen.findByRole('tab', { name: 'Custom code' }));
        await typeScript('BT:SCRIPT:KEY HID:0C:00E9');
        await userEvent.click(screen.getByRole('button', { name: 'Test' }));
        await waitFor(() => expect(status()).toHaveTextContent(said));
        expect(hub.sendAction).not.toHaveBeenCalled();
      });

      it('says which step the Hub refused', async () => {
        const { hub } = await openCustom();
        hub.sendAction.mockImplementation(async (action: string) => btRefusedFixture(action));
        await typeScript('BT:SCRIPT:KEY HID:0C:00E9');
        await userEvent.click(screen.getByRole('button', { name: 'Test' }));
        await waitFor(() =>
          expect(status()).toHaveTextContent('Step 1 not sent: Bluetooth stack not running'),
        );
        expect(status()).toHaveClass('error');
      });

      it('stops a run on its way, then lets it be tested again', async () => {
        const { hub } = await openCustom();
        await typeScript('BT:SCRIPT:WAIT 10000');
        await userEvent.click(screen.getByRole('button', { name: 'Test' }));
        expect(screen.getByRole('button', { name: 'Save' })).toHaveAttribute('aria-busy', 'true');
        await userEvent.click(screen.getByRole('button', { name: 'Stop' }));
        await waitFor(() => expect(status()).toHaveTextContent('Macro stopped'));
        expect(status()).not.toHaveClass('error');
        expect(screen.getByRole('button', { name: 'Test' })).toBeEnabled();
        expect(hub.sendAction).not.toHaveBeenCalled();
      });

      it('stops a run on its way when the screen goes away', async () => {
        const stop = vi.spyOn(BtMacroRun.prototype, 'stop');
        await openCustom();
        await typeScript('BT:SCRIPT:WAIT 10000');
        await userEvent.click(screen.getByRole('button', { name: 'Test' }));
        expect(screen.getByRole('button', { name: 'Stop' })).toBeVisible();
        const [run] = stop.mock.contexts as BtMacroRun[];
        expect(run.running).toBe(true);

        cleanup();
        expect(run.running).toBe(false);
        stop.mockRestore();
      });
    });

    it('lets the user leave once a save asked to leave during is done', async () => {
      const { http, router } = await openCustom();
      let answer: (reply: unknown) => void = () => {};
      http.post.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
      await userEvent.click(screen.getByRole('button', { name: 'Search' }));
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));

      await router.navigate('/devices');
      expect(router.leavePending).toBe(true);
      answer({ ok: true });
      await waitFor(() => expect(router.leavePending).toBe(false));
      expect(window.location.hash).toBe('#/devices');
    });

    it('links the HID code reference in a new tab', async () => {
      await openCustom();
      const link = screen.getByRole('link', { name: 'Bluetooth HID code reference' });
      expect(link).toHaveAttribute('target', '_blank');
      expect(link).toHaveAttribute('rel', 'noopener noreferrer');
    });
  });

  describe('MQTT', () => {
    it('previews the topic and pulse, test-publishes and saves the command', async () => {
      const { http } = renderScreen('3010', 'mqtt');
      expect(await screen.findByText('harmony/hub/button/Plug/{command}')).toBeVisible();
      expect(screen.getByText('Payload 1, then 0 after 1,000 ms')).toBeVisible();

      await userEvent.click(screen.getByRole('button', { name: 'PowerOn' }));
      expect(screen.getByText('harmony/hub/button/Plug/PowerOn')).toBeVisible();

      await userEvent.click(screen.getByRole('button', { name: 'Test publish' }));
      expect(http.post).toHaveBeenCalledWith('/api/device-mqtt-test', {
        deviceId: '3010',
        device: 'Plug',
        command: 'PowerOn',
        pulseMs: 1000,
      });
      expect(status()).toHaveTextContent(`Published on ${mqttTestPulseFixture.topic}.`);

      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/command-save', {
        deviceId: '3010',
        name: 'PowerOn',
        raw: 'G:MQTT:PowerOn',
      });
      await waitFor(() =>
        expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveValue(''),
      );
    });

    it('says what a remote shows once a command added goes past its limit', async () => {
      const commands = Array.from({ length: 255 }, (_, n) => ({ name: `C${n}`, keyCode: 'x' }));
      renderScreen('3095', 'mqtt', undefined, undefined, {
        extra: [{ ...plug, id: '3095', name: 'Full', commands }],
      });
      await userEvent.click(await screen.findByRole('button', { name: 'PowerOn' }));
      expect(document.querySelector('.banner')).toBeNull();

      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(await screen.findByText(/^Full has 256 commands\./)).toBeVisible();
      expect(screen.getByText('PowerOn added.', { exact: false })).toBeVisible();
    });

    it('asks for a name before a test, refuses one the device has, and says a broker is down', async () => {
      const { http } = renderScreen('3010', 'mqtt', async () => {
        throw new HubError('http', 'MQTT broker not connected', { status: 503 });
      });
      await userEvent.click(await screen.findByRole('button', { name: 'Test publish' }));
      expect(http.post).not.toHaveBeenCalled();
      expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveAccessibleDescription(
        'Enter a command name.',
      );

      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'PowerToggle');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveAccessibleDescription(
        'Another command of this device has this name.',
      );
      await userEvent.click(screen.getByRole('button', { name: 'Test publish' }));
      expect(status()).toHaveTextContent('MQTT broker not connected');
    });
  });

  describe('HTTP and TCP', () => {
    const command = () => screen.getByRole('form', { name: 'New command' });

    it('saves the connection, keeps a secret left empty and forgets it once sent', async () => {
      const { http, inventoryHttp } = renderScreen('3030', 'http', async () => ({ ok: true }));
      const form = within(await screen.findByRole('form', { name: 'Connection' }));
      const token = form.getByLabelText('Token');
      expect(form.getByLabelText('Host or IP address')).toHaveValue('hue.lan');
      expect(token).toHaveAccessibleDescription('Left empty, the stored one is kept.');
      // 443 is the port a TLS device uses without one: the address stays, and so does the token.
      await userEvent.type(form.getByLabelText('Port'), '443');
      expect(token).toHaveAccessibleDescription('Left empty, the stored one is kept.');
      await userEvent.clear(form.getByLabelText('Port'));
      await userEvent.clear(form.getByLabelText('Timeout (ms)'));
      await userEvent.type(form.getByLabelText('Timeout (ms)'), '5000');
      await userEvent.click(form.getByRole('button', { name: 'Save connection' }));

      expect(http.post).toHaveBeenCalledWith('/api/device-save', {
        deviceId: '3030',
        netHost: 'hue.lan',
        netPort: 0,
        netTls: true,
        netTlsVerify: 'pin',
        netTimeoutMs: 5000,
        httpHeaders: [],
        httpAuthType: 'bearer',
        httpUser: '',
      });
      await waitFor(() => expect(form.getByRole('status')).toHaveTextContent('Connection saved.'));
      expect(inventoryHttp.get).toHaveBeenCalledTimes(2);
      expect(token).toHaveAccessibleDescription('Left empty, the stored one is kept.');

      await userEvent.type(token, 's3cret');
      await userEvent.click(form.getByRole('button', { name: 'Save connection' }));
      expect(http.post).toHaveBeenLastCalledWith(
        '/api/device-save',
        expect.objectContaining({ httpToken: 's3cret' }),
      );
      await waitFor(() => expect(token).toHaveValue(''));
    });

    it('asks for the token again once the address changes, and keeps it after the save', async () => {
      const { http } = renderScreen('3030', 'http', async () => ({ ok: true }));
      const form = within(await screen.findByRole('form', { name: 'Connection' }));
      const token = form.getByLabelText('Token');
      await userEvent.type(form.getByLabelText('Port'), '8443');
      expect(token).toHaveAccessibleDescription(
        'The Hub drops the stored one when the host, port or TLS changes: type it again.',
      );

      await userEvent.click(form.getByRole('button', { name: 'Save connection' }));
      expect(token).toHaveAccessibleDescription(
        'Type it again: the new address drops the stored one.',
      );
      expect(http.post).not.toHaveBeenCalled();

      await userEvent.type(token, 's3cret');
      await userEvent.click(form.getByRole('button', { name: 'Save connection' }));
      expect(http.post).toHaveBeenCalledWith(
        '/api/device-save',
        expect.objectContaining({ netPort: 8443, httpToken: 's3cret' }),
      );
      // The Hub holds the new token at the new address: left empty, it is kept again.
      await waitFor(() =>
        expect(token).toHaveAccessibleDescription('Left empty, the stored one is kept.'),
      );
      expect(token).toHaveValue('');
    });

    it('tests the connection after saving it, and shows a refused key as a failure', async () => {
      const { http } = renderScreen('3030', 'http', async (path) =>
        path === '/api/device-net-test' ? { ok: false, error: 'pinned key changed' } : { ok: true },
      );
      const form = within(await screen.findByRole('form', { name: 'Connection' }));
      await userEvent.click(form.getByRole('button', { name: 'Test connection' }));

      expect(http.post.mock.calls.map(([path]) => path)).toEqual([
        '/api/device-save',
        '/api/device-net-test',
      ]);
      expect(http.post).toHaveBeenLastCalledWith(
        '/api/device-net-test',
        { id: '3030' },
        { timeoutMs: 65000 },
      );
      await waitFor(() =>
        expect(form.getByRole('status')).toHaveTextContent('Test failed. · pinned key changed'),
      );
    });

    it('forgets a pinned key, offered only while the check is a pin', async () => {
      const { http } = renderScreen('3030', 'http', async () => ({ ok: true, removed: false }));
      const form = within(await screen.findByRole('form', { name: 'Connection' }));
      await userEvent.click(form.getByRole('button', { name: 'Forget pinned key' }));
      expect(http.post).toHaveBeenCalledWith('/api/device-net-pin-forget', { id: '3030' });
      expect(form.getByRole('status')).toHaveTextContent('No key was pinned.');

      await userEvent.selectOptions(form.getByLabelText('Certificate check'), 'verify');
      expect(form.queryByRole('button', { name: 'Forget pinned key' })).toBeNull();
      await userEvent.click(form.getByRole('switch', { name: 'Use TLS' }));
      expect(form.queryByLabelText('Certificate check')).toBeNull();
    });

    it('refuses a connection without a host, and saves nothing', async () => {
      const { http } = renderScreen('3030', 'http');
      const form = within(await screen.findByRole('form', { name: 'Connection' }));
      await userEvent.clear(form.getByLabelText('Host or IP address'));
      await userEvent.type(form.getByLabelText('Headers'), 'no colon');
      await userEvent.click(form.getByRole('button', { name: 'Test connection' }));
      expect(form.getByLabelText('Host or IP address')).toHaveAccessibleDescription(
        'Enter a host.',
      );
      expect(form.getByLabelText('Headers')).toHaveAccessibleDescription(
        'Each line is “Name: value”.',
      );
      expect(http.post).not.toHaveBeenCalled();
    });

    it('saves an HTTP command, then runs it by name', async () => {
      const { http } = renderScreen('3030', 'http', async () => ({ ok: true, status: 204 }));
      const form = within(await screen.findByRole('form', { name: 'New command' }));
      await userEvent.type(form.getByRole('textbox', { name: 'Command name' }), 'off');
      await userEvent.click(form.getByRole('button', { name: 'Save and test' }));
      expect(form.getByRole('textbox', { name: 'Command name' })).toHaveAccessibleDescription(
        'Another command of this device has this name.',
      );

      await userEvent.clear(form.getByRole('textbox', { name: 'Command name' }));
      await userEvent.type(form.getByRole('textbox', { name: 'Command name' }), 'Scene');
      await userEvent.selectOptions(form.getByLabelText('Method'), 'PUT');
      await userEvent.type(form.getByLabelText('Path'), 'scene/{{command} 2');
      await userEvent.type(form.getByLabelText('Body'), 'on');
      await userEvent.click(form.getByRole('radio', { name: /Fire once/ }));
      await userEvent.click(form.getByRole('button', { name: 'Save and test' }));
      // The Hub would store a path with a space as `/`; the missing `/` it gets in front.
      expect(form.getByLabelText('Path')).toHaveAccessibleDescription(
        'No spaces in a path: write %20.',
      );
      expect(http.post).not.toHaveBeenCalledWith('/api/command-save', expect.anything());
      await userEvent.type(form.getByLabelText('Path'), '{Backspace}{Backspace}');
      await userEvent.click(form.getByRole('button', { name: 'Save and test' }));

      expect(http.post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '3030',
        name: 'Scene',
        commandClass: 'fire_once',
        httpMethod: 'PUT',
        httpPath: '/scene/{command}',
        httpBody: 'on',
        httpContentType: '',
        httpHeaders: [],
      });
      await waitFor(() =>
        expect(http.post).toHaveBeenLastCalledWith(
          '/api/device-net-test',
          { id: '3030', command: 'Scene' },
          { timeoutMs: 65000 },
        ),
      );
      expect(form.getByRole('status')).toHaveTextContent('Test passed. · HTTP 204');
      expect(form.getByRole('textbox', { name: 'Command name' })).toHaveValue('');
    });

    it('saves a combined device’s TCP connection and command over its transport', async () => {
      const { http } = renderScreen('3040', 'tcp', async () => ({ ok: true }));
      const form = within(await screen.findByRole('form', { name: 'Connection' }));
      expect(form.queryByLabelText('Headers')).toBeNull();
      await userEvent.click(form.getByRole('button', { name: 'Test connection' }));
      expect(http.post).toHaveBeenCalledWith('/api/device-save', {
        deviceId: '3040',
        tcp: {
          netHost: 'avr.lan',
          netPort: 23,
          netTls: false,
          netTlsVerify: 'verify',
          netTimeoutMs: 3000,
          tcpCloseDelayMs: 0,
        },
      });
      expect(form.getByRole('spinbutton', { name: 'Wait before closing (ms)' })).toHaveValue(0);
      await waitFor(() =>
        expect(http.post).toHaveBeenLastCalledWith(
          '/api/device-net-test',
          { id: '3040', transport: 'tcp' },
          { timeoutMs: 65000 },
        ),
      );

      const editor = within(command());
      await userEvent.type(editor.getByLabelText('Command name'), 'PowerOn');
      await userEvent.selectOptions(editor.getByLabelText('Format'), 'hex');
      await userEvent.type(editor.getByLabelText('Data to send'), '50 57 4');
      await userEvent.click(editor.getByRole('button', { name: 'Save' }));
      expect(editor.getByLabelText('Data to send')).toHaveAccessibleDescription(
        'Hex digits in pairs only.',
      );
      await userEvent.type(editor.getByLabelText('Data to send'), 'F');
      await userEvent.click(editor.getByRole('button', { name: 'Save' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/command-save', {
        deviceId: '3040',
        name: 'PowerOn',
        commandClass: 'auto',
        tcpPayload: '50 57 4F',
        tcpFormat: 'hex',
        transport: 'tcp',
      });
    });
  });

  describe('plugins', () => {
    it('lists the plugin’s catalogue with its IR pill, and marks what the device has', async () => {
      const { http } = renderScreen('3050', 'plugin');
      const list = await screen.findByRole('list', { name: 'Catalogue' });
      expect(http.get).toHaveBeenCalledWith('/api/plugins');
      expect(
        within(list)
          .getAllByRole('listitem')
          .map((row) => row.textContent?.replace(/\s+/g, ' ').trim()),
      ).toEqual([
        'Home PLUGIN:samsung-tv:KEY_HOME Added',
        'HDMI 2 PLUGIN:samsung-tv:KEY_HDMI2 IR',
        'Volume PLUGIN:samsung-tv:SET_VOLUME',
      ]);
      expect(within(list).getByText('IR')).toHaveClass('active');

      await userEvent.type(screen.getByRole('searchbox', { name: 'Filter commands' }), 'zz');
      expect(screen.getByText('No command matches “zz”.')).toBeVisible();
    });

    it('adds one command with its range, and all those missing in one write', async () => {
      const { http } = renderScreen('3050', 'plugin', async () => ({ ok: true, count: 1 }));
      await userEvent.click(await screen.findByRole('button', { name: 'Add Volume' }));
      expect(http.post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '3050',
        name: 'Volume',
        raw: 'PLUGIN:samsung-tv:SET_VOLUME',
        range: [0, 100],
      });
      await waitFor(() => expect(status()).toHaveTextContent('Volume added.'));

      await userEvent.click(screen.getByRole('button', { name: 'Add all (1)' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/commands-batch', {
        deviceId: '3050',
        commands: [
          {
            name: 'HDMI 2',
            raw: 'PLUGIN:samsung-tv:KEY_HDMI2',
            irKeyCode: 'G:GoVideoO1 32 Bit:()(0xE0E07D82)():3',
            irWhen: 'hdmi_via_ir',
          },
        ],
      });
      await waitFor(() => expect(status()).toHaveTextContent('1 command added.'));
    });

    it('adds all only the missing commands the filter shows', async () => {
      const { http } = renderScreen('3050', 'plugin', async () => ({ ok: true, count: 1 }));
      expect(await screen.findByRole('button', { name: 'Add all (2)' })).toBeEnabled();
      await userEvent.type(screen.getByRole('searchbox', { name: 'Filter commands' }), 'vol');
      await userEvent.click(screen.getByRole('button', { name: 'Add all (1)' }));
      expect(http.post).toHaveBeenLastCalledWith('/api/commands-batch', {
        deviceId: '3050',
        commands: [{ name: 'Volume', raw: 'PLUGIN:samsung-tv:SET_VOLUME', range: [0, 100] }],
      });

      await userEvent.clear(screen.getByRole('searchbox', { name: 'Filter commands' }));
      await userEvent.type(screen.getByRole('searchbox', { name: 'Filter commands' }), 'home');
      expect(screen.getByRole('button', { name: 'Add all (0)' })).toBeDisabled();
    });

    it('says how many were added when the Hub refuses a later piece, and shows them', async () => {
      const { inventoryHttp } = renderScreen('3050', 'plugin', async () => {
        throw new CommandsPartlySaved(1, new HubError('http', 'Request body too large'));
      });
      await userEvent.click(await screen.findByRole('button', { name: 'Add all (2)' }));
      await waitFor(() =>
        expect(status()).toHaveTextContent(
          '1 command added, then the Hub refused the rest: Request body too large',
        ),
      );
      expect(inventoryHttp.get).toHaveBeenCalledTimes(2);
    });

    it('adds a sequence of the plugin with its steps, after the commands they name', async () => {
      const sequencePlugin = {
        ...cataloguePlugin,
        device_definition: {
          device_type: 'samsungtv',
          default_commands: [
            {
              name: 'Wake',
              transport: 'macro',
              macroSteps: [
                { type: 'command', command: 'Check', stopOnError: true },
                { type: 'delay', delay: 500 },
              ],
            },
            { name: 'Check', keyCode: 'PLUGIN:samsung-tv:CHECK' },
          ],
        },
      };
      const { http } = renderScreen(
        '3050',
        'plugin',
        async () => ({ ok: true, count: 1 }),
        async () => ({ ...pluginsFixture, plugins: [sequencePlugin] }),
      );
      const list = await screen.findByRole('list', { name: 'Catalogue' });
      expect(within(list).getAllByRole('listitem')[0]).toHaveTextContent('2 steps');

      await userEvent.click(screen.getByRole('button', { name: 'Add all (2)' }));
      await waitFor(() => expect(status()).toHaveTextContent('2 commands added.'));
      expect(http.post.mock.calls).toEqual([
        [
          '/api/commands-batch',
          { deviceId: '3050', commands: [{ name: 'Check', raw: 'PLUGIN:samsung-tv:CHECK' }] },
        ],
        [
          '/api/command-save',
          {
            deviceId: '3050',
            name: 'Wake',
            transport: 'macro',
            commandClass: 'auto',
            macroSteps: [
              { type: 'command', command: 'Check', stopOnError: true },
              { type: 'delay', delay: 500 },
            ],
          },
        ],
      ]);
      // The sequence is on the device now; the mocked batch stored nothing.
      expect(screen.queryByRole('button', { name: 'Add Wake' })).toBeNull();
    });

    it('says so when the plugins cannot be read', async () => {
      renderScreen('3050', 'plugin', undefined, async () => {
        throw new HubError('network', 'Hub unreachable');
      });
      expect(
        await screen.findByText('The plugin’s commands could not be read: Hub unreachable'),
      ).toBeVisible();
    });

    it('keeps a custom command being typed, and the filter, across a switch of tab', async () => {
      renderScreen('3050', 'plugin');
      await userEvent.type(
        await screen.findByRole('searchbox', { name: 'Filter commands' }),
        'vol',
      );
      await userEvent.click(screen.getByRole('tab', { name: 'Custom code' }));
      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'Netflix');
      await userEvent.type(screen.getByLabelText('Plugin keycode'), 'NETFLIX');

      await userEvent.click(screen.getByRole('tab', { name: 'Catalogue' }));
      expect(screen.getByRole('searchbox', { name: 'Filter commands' })).toHaveValue('vol');
      expect(screen.getByRole('textbox', { name: 'Command name', hidden: true })).not.toBeVisible();
      await userEvent.click(screen.getByRole('tab', { name: 'Custom code' }));
      expect(screen.getByRole('textbox', { name: 'Command name' })).toHaveValue('Netflix');
      expect(screen.getByLabelText('Plugin keycode')).toHaveValue('NETFLIX');
    });

    it('saves a custom action for the device’s plugin, then sends it', async () => {
      const { http } = renderScreen('3050', 'plugin');
      await userEvent.click(await screen.findByRole('tab', { name: 'Custom code' }));
      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'Netflix');
      // Another plugin's code would be sent to this one: it goes to that plugin's transport.
      await userEvent.type(screen.getByLabelText('Plugin keycode'), 'PLUGIN:other:x');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(screen.getByLabelText('Plugin keycode')).toHaveAccessibleDescription(
        'This code is for other: pick that plugin’s transport to add it.',
      );
      expect(http.post).not.toHaveBeenCalledWith('/api/command-save', expect.anything());
      await userEvent.clear(screen.getByLabelText('Plugin keycode'));
      await userEvent.type(screen.getByLabelText('Plugin keycode'), 'PLUGIN:samsung-tv:NETFLIX');
      await userEvent.click(screen.getByRole('button', { name: 'Save' }));
      expect(http.post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '3050',
        name: 'Netflix',
        raw: 'PLUGIN:samsung-tv:NETFLIX',
      });

      await userEvent.type(screen.getByRole('textbox', { name: 'Command name' }), 'Hdmi1');
      await userEvent.type(screen.getByLabelText('Plugin keycode'), 'KEY_HDMI1');
      await userEvent.click(screen.getByRole('button', { name: 'Save and test' }));
      expect(http.post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '3050',
        name: 'Hdmi1',
        raw: 'PLUGIN:samsung-tv:KEY_HDMI1',
      });
      await waitFor(() =>
        expect(http.post).toHaveBeenLastCalledWith('/api/ir-send', {
          deviceId: '3050',
          command: 'Hdmi1',
          live: true,
        }),
      );
      expect(status()).toHaveTextContent('Sent Hdmi1 to Samsung');
    });
  });

  describe('a combined device', () => {
    it('picks among the transports it can add to, and saves over the one picked', async () => {
      const { http, showTransport } = renderScreen('3020', 'bt');
      const transport = await screen.findByRole('combobox', { name: 'Transport' });
      expect(
        within(transport)
          .getAllByRole('option')
          .map((o) => o.textContent),
      ).toEqual(['IR', 'Bluetooth', 'MQTT']);
      expect(screen.queryByRole('button', { name: 'Add Home' })).toBeNull();

      await userEvent.click(screen.getByRole('button', { name: 'Add Back' }));
      expect(http.post).toHaveBeenCalledWith('/api/command-save', {
        deviceId: '3020',
        name: 'Back',
        raw: 'HID:0C:0224',
        transport: 'bt',
      });

      await userEvent.selectOptions(transport, 'mqtt');
      await waitFor(() => expect(window.location.hash).toBe('#/devices/3020/commands/add/mqtt'));
      await showTransport('mqtt');
      expect(await screen.findByRole('button', { name: 'Test publish' })).toBeVisible();
    });

    it('shows the transport it stays on when the user keeps editing', async () => {
      const { router } = renderScreen('3020', 'mqtt');
      await userEvent.type(await screen.findByRole('textbox', { name: 'Command name' }), 'Scene');
      const transport = screen.getByRole('combobox', { name: 'Transport' });

      await userEvent.selectOptions(transport, 'bt');
      expect(router.leavePending).toBe(true);
      router.cancelLeave();

      await waitFor(() => expect(transport).toHaveValue('mqtt'));
      // The same select all along, so the dialog can give it the focus back.
      expect(screen.getByRole('combobox', { name: 'Transport' })).toBe(transport);
      expect(window.location.hash).toBe('#/devices/3020/commands/add/mqtt');
    });

    it('drops the answer of a test made before another transport was picked', async () => {
      const { hub, showTransport } = renderScreen('3020', 'bt');
      let answer: (ack: HubAck) => void = () => {};
      hub.sendAction.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
      await userEvent.click(await screen.findByRole('button', { name: 'Test Back on the host' }));
      expect(hub.sendAction).toHaveBeenCalledWith('bt_key', {
        key: 'HID:0C:0224',
        keyAction: 'tap',
        target: '11:22:33:44:55:66',
      });

      await showTransport('mqtt');
      answer(btRefusedFixture('bt_key'));
      await new Promise((resolve) => setTimeout(resolve, 0));
      expect(status()).toHaveTextContent('');
    });

    it('says so for a transport it has no creator for', async () => {
      renderScreen('3020', 'http');
      expect(
        await screen.findByText('Commands of this kind cannot be added here yet.'),
      ).toBeVisible();
    });

    it('says so for a device the Hub does not have', async () => {
      renderScreen('9999', 'bt');
      expect(await screen.findByText(NOT_FOUND)).toBeVisible();
    });
  });
});
