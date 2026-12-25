import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { SnackbarService } from '../../../lib/components/snackbar.svelte.js';
import type { RouteParams } from '../../../lib/router/match';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import { TemplateCatalog, type DeviceTemplate } from '../../../lib/services/device-templates';
import type { NewDevice } from '../../../lib/services/devices';
import { HubError } from '../../../lib/services/http';
import { InventoryStore, type InventoryHttp } from '../../../lib/services/inventory.svelte';
import type { Device, InstalledPlugin, MarketplacePlugin } from '../../../lib/services/types';
import { customIconsFixture, iconNamesFixture } from '../../../test/fixtures/icons';
import { runningPlugin } from '../../../test/fixtures/plugins';
import { mockHubHttp } from '../../../test/mock-hub-http';
import DeviceWizardScreen from './DeviceWizardScreen.svelte';

const tvPlugin: InstalledPlugin = {
  ...runningPlugin,
  device_definition: {
    device_type: 'demotv',
    display_name: 'Demo TV',
    config_fields: [{ key: 'host', label: 'Hostname / IP Address', type: 'string' }],
    default_commands: [{ name: 'PowerOn' }],
  },
};

/** A plugin the repositories offer, with the plugin the Hub lists once it is installed. */
const receiverOffer: MarketplacePlugin = {
  id: 'demo-receiver',
  name: 'Demo Receiver',
  version: '2.0.0',
  download_url: 'https://example.com/plugins/demo-receiver-2.0.0.tar.gz',
  sha256: 'b'.repeat(64),
  device_definition: { device_type: 'receiver', display_name: 'Demo Receiver' },
  compatible: true,
};
const receiverPlugin: InstalledPlugin = {
  ...runningPlugin,
  id: 'demo-receiver',
  name: 'Demo Receiver',
  manifest: {},
  device_definition: { device_type: 'receiver', display_name: 'Demo Receiver' },
};

const template: DeviceTemplate = {
  schema: 1,
  name: 'Demo AVR',
  manufacturer: 'Demo',
  model: 'X1',
  icon: 'receiver',
  transports: {
    tcp: { label: 'Telnet', default: true, connection: { netHost: '{{host}}', netPort: 23 } },
    plugin: { label: 'Receiver plugin', id: 'demo-receiver', config: { host: '{{host}}' } },
  },
  setup: {
    message: 'Turn on network control.',
    fields: [{ key: 'host', label: 'IP address', type: 'string', required: true }],
  },
  commands: [{ name: 'PowerOn', transport: 'tcp', tcpPayload: 'PWON\\r' }],
};

/** The template repository, answering from jsDelivr; `changes` alter the Demo AVR template. */
function templateCatalog(changes: Partial<DeviceTemplate> = {}): TemplateCatalog {
  const files: Record<string, unknown> = {
    'devices/index.json': {
      schema: 1,
      templates: [
        { id: 'demo-avr', name: 'Demo AVR', file: 'devices/demo-avr.json', transports: ['tcp'] },
        { id: 'kodi', name: 'Kodi', file: 'devices/kodi.json', description: 'Media center' },
      ],
    },
    'devices/demo-avr.json': { ...template, ...changes },
  };
  return new TemplateCatalog(async (url) => {
    const file = String(url).replace(/^.*@main\//, '');
    return new Response(JSON.stringify(files[file]), { status: file in files ? 200 : 404 });
  });
}

interface HubOptions {
  /** What a device save throws. */
  refuse?: unknown;
  /** Answers a save without storing the device. */
  forget?: boolean;
  /** Fails reading the device list, always or once a device was saved, until `listing.fails` is cleared. */
  listFails?: 'always' | 'after a save';
  /** Loses the answer to the first save, having stored the device, nothing, or another device. */
  loseReply?: 'stored' | 'not stored' | 'another';
  /** Installing a plugin removes the demo TV plugin, as from another window. */
  dropTvOnInstall?: boolean;
  /** Holds each save's answer until `answer()`. */
  holdSaves?: boolean;
}

/** A Hub that stores the devices it is sent and lists them back (docs/API.md 3.1, 3.2). */
function fakeHub(options: HubOptions = {}) {
  let devices: Device[] = [{ id: '1', name: 'Demo AVR', type: 'IR', commands: [] }];
  let installed: InstalledPlugin[] = [tvPlugin];
  const saves: NewDevice[] = [];
  const listing: { fails: HubOptions['listFails'] | false } = { fails: options.listFails ?? false };
  let answer = () => {};
  const http = mockHubHttp(
    async (path: string) => {
      if (path === '/api/inventory') {
        if (listing.fails === 'always' || (listing.fails && saves.length > 0)) {
          throw new Error('Network error');
        }
        return { devices };
      }
      if (path === '/api/plugins') return { ok: true, plugins: installed };
      if (path.startsWith('/api/plugins/marketplace')) return { marketplace: [receiverOffer] };
      if (path === '/api/icons') return iconNamesFixture;
      if (path === '/api/custom-icons') return customIconsFixture;
      if (path === '/api/ha-bridge') {
        return {
          connected: true,
          instance: '8a0c5bd3e2c14b8f9d7e6a5b4c3d2e1f',
          name: 'Home',
          since: 1764769000,
          devices: 2,
          notExported: 0,
        };
      }
      throw new Error(`unexpected GET ${path}`);
    },
    async (path: string, body: NewDevice) => {
      if (path === '/api/plugins/install') {
        if (options.dropTvOnInstall) installed = installed.filter((plugin) => plugin !== tvPlugin);
        installed = [...installed, receiverPlugin];
        return { ok: true };
      }
      // A pairing done at once. Its config holds only declared fields (docs/PLUGINS.md): here
      // the address the TV answered from.
      if (path === '/api/plugins/pair') {
        return { ok: true, stage: 'done', config: { host: '192.0.2.40' } };
      }
      if (path !== '/api/device-save') throw new Error(`unexpected POST ${path}`);
      saves.push(body);
      if (options.holdSaves) await new Promise<void>((resolve) => (answer = resolve));
      if (options.refuse) throw options.refuse;
      const id = String(6 + saves.length);
      const lost = saves.length === 1 ? options.loseReply : undefined;
      // The Hub keeps "<" and ">" out of names.
      const name = lost === 'another' ? 'Kitchen' : body.name.replace(/[<>]/g, '');
      if (!options.forget && lost !== 'not stored') {
        devices = [...devices, { ...body, name, id, commands: body.commands ?? [] }];
      }
      if (lost) throw new HubError('timeout', 'The Hub did not answer within 12000 ms');
      return { ok: true, deviceId: id, id };
    },
  );
  return { http, saves, listing, answer: () => answer() };
}

function open(params: RouteParams = {}, hub = fakeHub(), templates = templateCatalog()) {
  const router = createRouter();
  const navigate = vi.spyOn(router, 'navigate').mockResolvedValue();
  const snackbar = new SnackbarService();
  const store = { configRevisions: {}, staleFiles: [], markFresh: vi.fn() };
  render(DeviceWizardScreen, {
    context: routerContext(router),
    props: {
      params,
      http: hub.http,
      inventory: new InventoryStore({ ...hub.http, baseUrl: '' } as InventoryHttp, store),
      session: { status: 'signed-in' },
      snackbar,
      templates,
    },
  });
  return { ...hub, router, navigate, snackbar };
}

const click = (name: RegExp | string) => userEvent.click(screen.getByRole('button', { name }));
const field = (name: string) => screen.getByRole('textbox', { name });
const unsure =
  'The Hub did not confirm the device (The Hub did not answer within 12000 ms). It may have been created: check the device list before trying again.';

/** Where the wizard goes on for a device created without commands. */
const commandsStep = (id: string) => `/devices/new/type/commands/${id}`;
const stepNames = () =>
  within(screen.getByRole('navigation', { name: 'Wizard steps' }))
    .getAllByRole('button')
    .map((step) => step.textContent);

/** Fills an infrared device in and asks to create it. */
async function createInfrared(name: string): Promise<void> {
  await click(/^Infrared/);
  await userEvent.type(field('Name'), name);
  await userEvent.type(field('Manufacturer'), 'LG');
  await userEvent.type(field('Model'), 'C2');
  await click('Next: Icon');
  await click('Create device');
}

describe('DeviceWizardScreen', () => {
  it('creates an infrared device, keeping what was typed while a field is missing', async () => {
    const hub = open();
    await click(/^Infrared/);
    await userEvent.type(field('Name'), 'Living TV');
    await click('Next: Icon');

    expect(screen.getByText('Give the manufacturer.')).toBeInTheDocument();
    expect(field('Name')).toHaveValue('Living TV');

    await userEvent.type(field('Manufacturer'), 'LG');
    await userEvent.type(field('Model'), 'C2');
    await click('Next: Icon');
    await userEvent.click(screen.getByRole('radio', { name: 'AV receiver / amplifier' }));
    await click('Create device');

    await waitFor(() =>
      expect(hub.navigate).toHaveBeenCalledWith(commandsStep('7'), { replace: true }),
    );
    expect(hub.saves).toEqual([
      { name: 'Living TV', manufacturer: 'LG', model: 'C2', icon: 'receiver', type: 'IR' },
    ]);
    expect(hub.snackbar.current?.message).toBe('Living TV created');
    expect(hub.router.leavePending).toBe(false);
  });

  it('counts a Commands step for a device that comes without commands, not for the others', async () => {
    open();
    await click(/^Infrared/);
    expect(stepNames()).toEqual(['Type', 'Details', 'Icon', 'Commands']);
    expect(screen.getByText('Step 2 of 4')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Commands' })).toBeDisabled();

    for (const kind of [/^Bluetooth/, /^MQTT/, /^Demo TV/]) {
      await click('Back');
      await click(kind);
      expect(stepNames()).toEqual(['Type', 'Details', 'Icon']);
    }

    // A Combined device has the commands of its plugins, and none of its other transports.
    await click('Back');
    await click(/^Combined/);
    await click('IR');
    expect(stepNames()).toContain('Commands');
    // The Demo TV plugin is still picked.
    await click('Plugin');
    expect(stepNames()).not.toContain('Commands');
  });

  it('opens a device created with commands on its page', async () => {
    const hub = open();
    await click(/^MQTT/);
    await userEvent.type(field('Name'), 'Lamp');
    await userEvent.type(field('Manufacturer'), 'Ikea');
    await userEvent.type(field('Model'), 'Tradfri');
    await click('Next: Icon');
    await click('Create device');

    await waitFor(() => expect(hub.navigate).toHaveBeenCalledWith('/devices/7', { replace: true }));
  });

  it('creates one device on a double click', async () => {
    const hub = open();
    await click(/^Infrared/);
    await userEvent.type(field('Name'), 'TV');
    await userEvent.type(field('Manufacturer'), 'LG');
    await userEvent.type(field('Model'), 'C2');
    await click('Next: Icon');
    await userEvent.dblClick(screen.getByRole('button', { name: 'Create device' }));

    await waitFor(() => expect(hub.navigate).toHaveBeenCalled());
    expect(hub.saves).toHaveLength(1);
  });

  it('goes on to Commands from a template that brings none', async () => {
    const hub = open({}, fakeHub(), templateCatalog({ commands: [] }));
    await click(/^From a template/);
    await click(/^Demo AVR/);
    await userEvent.type(
      await screen.findByRole('textbox', { name: 'IP address (required)' }),
      '10.0.0.5',
    );
    expect(stepNames()).toEqual(['Type', 'Template', 'Setup', 'Commands']);
    await click('Create device');

    await waitFor(() =>
      expect(hub.navigate).toHaveBeenCalledWith('/devices/new/template/commands/7', {
        replace: true,
      }),
    );
  });

  it('counts no Commands step while the plugin that brings the commands is not installed', async () => {
    const plugin = { id: 'demo-receiver', default: true, default_commands: true };
    open({}, fakeHub(), templateCatalog({ transports: { plugin }, commands: [] }));
    await click(/^From a template/);
    await click(/^Demo AVR/);

    expect(await screen.findByText('Step 3 of 3')).toBeInTheDocument();
    expect(stepNames()).toEqual(['Type', 'Template', 'Setup']);
  });

  it('stores an icon picked among all the icons by its file name', async () => {
    const hub = open();
    await click(/^Infrared/);
    await userEvent.type(field('Name'), 'Lamp');
    await userEvent.type(field('Manufacturer'), 'Acme');
    await userEvent.type(field('Model'), 'L1');
    await click('Next: Icon');

    // The legacy wizard's icons first, the TV ticked; the Hub's uploaded icons after them.
    expect(screen.getByRole('radio', { name: 'TV / display' })).toBeChecked();
    await click('Custom');
    await userEvent.click(await screen.findByRole('radio', { name: /^Kodi / }));
    await click('Create device');

    await waitFor(() => expect(hub.saves).toHaveLength(1));
    expect(hub.saves[0]).toMatchObject({ name: 'Lamp', icon: 'custom_kodi.png' });
  });

  it('keeps the input and shows why when the Hub refuses the device', async () => {
    const hub = open(
      {},
      fakeHub({ refuse: new HubError('http', 'HTTP 400', { status: 400, data: { ok: false } }) }),
    );
    await click(/^MQTT/);
    await userEvent.type(field('Name'), 'Lamp');
    await userEvent.type(field('Manufacturer'), 'Ikea');
    await userEvent.type(field('Model'), 'Tradfri');
    await click('Next: Icon');
    await click('Create device');

    expect(
      await screen.findByText(
        'The device was not created: The Hub refused the device: check the fields.',
      ),
    ).toBeInTheDocument();
    expect(hub.navigate).not.toHaveBeenCalled();
    await click('Back');
    expect(field('Name')).toHaveValue('Lamp');
    expect(field('Model')).toHaveValue('Tradfri');
  });

  it('says so when the Hub does not list the device it answered for', async () => {
    const hub = open({}, fakeHub({ forget: true }));
    await click(/^TCP/);
    await userEvent.type(field('Name'), 'AVR');
    await userEvent.type(field('Manufacturer'), 'Denon');
    await userEvent.type(field('Model'), 'X1');
    await click('Next: Icon');
    await click('Create device');

    expect(
      await screen.findByText(
        'AVR was created as device 7, but the list could not be read again: the Hub does not list it.',
      ),
    ).toBeInTheDocument();
    expect(hub.navigate).not.toHaveBeenCalled();
    expect(screen.getByRole('link', { name: 'Open AVR' })).toHaveAttribute('href', '#/devices/7');
  });

  it('never sends a created device again when the list cannot be read after it', async () => {
    const hub = open({}, fakeHub({ listFails: 'after a save' }));
    await click(/^Infrared/);
    await userEvent.type(field('Name'), 'TV');
    await userEvent.type(field('Manufacturer'), 'LG');
    await userEvent.type(field('Model'), 'C2');
    await click('Next: Icon');
    await click('Create device');

    expect(
      await screen.findByText(
        'TV was created as device 7, but the list could not be read again: Network error',
      ),
    ).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Create device' })).not.toBeInTheDocument();
    expect(hub.router.leavePending).toBe(false);

    await click('Read the list again');
    expect(await screen.findByText(/could not be read again: Network error/)).toBeInTheDocument();

    hub.listing.fails = false;
    await click('Read the list again');
    await waitFor(() =>
      expect(hub.navigate).toHaveBeenCalledWith(commandsStep('7'), { replace: true }),
    );
    expect(hub.saves).toHaveLength(1);
  });

  it('opens the device the Hub stored when its answer was lost, by its stored name', async () => {
    const hub = open({}, fakeHub({ loseReply: 'stored' }));
    // Stored as "Demo AVR", the name of device 1: device 7 is the one sent.
    await createInfrared('Demo <AVR>');

    await waitFor(() =>
      expect(hub.navigate).toHaveBeenCalledWith(commandsStep('7'), { replace: true }),
    );
    expect(hub.saves).toHaveLength(1);
    expect(hub.snackbar.current?.message).toBe('Demo AVR created');
  });

  it('says the device may exist when its answer was lost, and sends it again once it is not listed', async () => {
    const hub = open({}, fakeHub({ loseReply: 'not stored' }));
    await createInfrared('TV');

    expect(await screen.findByText(unsure)).toBeInTheDocument();
    expect(hub.navigate).not.toHaveBeenCalled();

    await click('Create device');
    await waitFor(() =>
      expect(hub.navigate).toHaveBeenCalledWith(commandsStep('8'), { replace: true }),
    );
    expect(hub.saves).toHaveLength(2);
  });

  it('does not take a device made elsewhere meanwhile for the one whose answer was lost', async () => {
    const hub = open({}, fakeHub({ loseReply: 'another' }));
    await createInfrared('TV');

    expect(await screen.findByText(unsure)).toBeInTheDocument();
    expect(hub.navigate).not.toHaveBeenCalled();
  });

  it('sends nothing again after a lost answer until the list can be read', async () => {
    const hub = open({}, fakeHub({ loseReply: 'stored', listFails: 'after a save' }));
    await createInfrared('TV');
    expect(await screen.findByText(unsure)).toBeInTheDocument();

    await click('Create device');
    expect(await screen.findByText(unsure)).toBeInTheDocument();
    expect(hub.saves).toHaveLength(1);

    hub.listing.fails = false;
    await click('Create device');
    await waitFor(() =>
      expect(hub.navigate).toHaveBeenCalledWith(commandsStep('7'), { replace: true }),
    );
    expect(hub.saves).toHaveLength(1);
  });

  it('sends nothing while the device list cannot be read', async () => {
    const hub = open({}, fakeHub({ listFails: 'always' }));
    await createInfrared('TV');

    expect(
      await screen.findByText('The device was not created: Network error'),
    ).toBeInTheDocument();
    expect(hub.saves).toEqual([]);

    hub.listing.fails = false;
    await click('Create device');
    await waitFor(() =>
      expect(hub.navigate).toHaveBeenCalledWith(commandsStep('7'), { replace: true }),
    );
  });

  it('says the device was not created when the session ended', async () => {
    open({}, fakeHub({ refuse: new HubError('unauthorized', 'Sign in again', { status: 401 }) }));
    await createInfrared('TV');

    expect(
      await screen.findByText('The device was not created: Sign in again'),
    ).toBeInTheDocument();
  });

  it('asks before leaving once something was chosen', async () => {
    const hub = open();
    await click(/^Bluetooth/);
    hub.navigate.mockRestore();
    await hub.router.navigate('/devices');

    expect(hub.router.leavePending).toBe(true);
  });

  it('holds Push back until the device is created, its save included', async () => {
    const hub = open({}, fakeHub({ holdSaves: true }));
    expect(hub.router.pushHeld).toBe(false);
    await click(/^Infrared/);
    expect(hub.router.pushHeld).toBe(true);

    await userEvent.type(field('Name'), 'TV');
    await userEvent.type(field('Manufacturer'), 'LG');
    await userEvent.type(field('Model'), 'C2');
    await click('Next: Icon');
    await click('Create device');
    await waitFor(() => expect(hub.saves).toHaveLength(1));
    expect(hub.router.pushHeld).toBe(true);

    hub.answer();
    await waitFor(() => expect(hub.navigate).toHaveBeenCalled());
    expect(hub.router.pushHeld).toBe(false);
  });

  it('opens on a plugin’s type from its card, with its settings and pairing', async () => {
    const hub = open({ plugin: 'demo-tv' });

    expect(await screen.findByRole('heading', { name: 'What is it?' })).toBeInTheDocument();
    expect(field('Name')).toHaveValue('Demo TV');
    expect(screen.getByRole('region', { name: 'Demo TV settings' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Pair with TV' })).toBeEnabled();

    await userEvent.type(field('Hostname / IP Address'), '10.0.0.9');
    await click('Next: Icon');
    await click('Create device');

    await waitFor(() => expect(hub.saves).toHaveLength(1));
    expect(hub.saves[0]).toMatchObject({
      name: 'Demo TV',
      type: 'plugin:demo-tv',
      plugin: 'demo-tv',
      config: { host: '10.0.0.9' },
    });
  });

  it('creates the device with what its pairing found, over the address typed', async () => {
    const hub = open({ plugin: 'demo-tv' });
    await userEvent.type(
      await screen.findByRole('textbox', { name: 'Hostname / IP Address' }),
      '10.0.0.9',
    );

    await click('Pair with TV');
    const sheet = within(await screen.findByRole('dialog'));
    expect(sheet.getByLabelText('Device address')).toHaveValue('10.0.0.9');
    // The plugin names the pairing's button, in the sheet too.
    await userEvent.click(sheet.getByRole('button', { name: 'Pair with TV' }));
    expect(await sheet.findByText('192.0.2.40')).toBeInTheDocument();
    expect(hub.http.post).toHaveBeenCalledWith(
      '/api/plugins/pair',
      { id: 'demo-tv', action: 'start', host: '10.0.0.9' },
      expect.anything(),
    );
    await userEvent.click(sheet.getAllByRole('button', { name: /^(Done|Close)$/ })[0]);
    await click('Next: Icon');
    await click('Create device');

    await waitFor(() => expect(hub.saves).toHaveLength(1));
    expect(hub.saves[0].config).toEqual({ host: '192.0.2.40' });
  });

  it('says so when the plugin of the address is not installed', async () => {
    open({ plugin: 'gone' });

    expect(
      await screen.findByText('The plugin gone is not installed: pick a device type.'),
    ).toBeInTheDocument();
    expect(
      screen.getByRole('heading', { name: 'How does the Hub control it?' }),
    ).toBeInTheDocument();
  });

  it('installs a plugin type the repositories offer, after asking', async () => {
    const hub = open();
    await click('Find plugins in the repositories');
    await userEvent.click(await screen.findByRole('button', { name: /^Demo Receiver/ }));

    const dialog = screen.getByRole('dialog', { name: 'Install Demo Receiver?' });
    expect(hub.http.post).not.toHaveBeenCalled();
    await userEvent.click(within(dialog).getByRole('button', { name: 'Install' }));

    expect(await screen.findByRole('heading', { name: 'What is it?' })).toBeInTheDocument();
    expect(hub.http.post).toHaveBeenCalledWith(
      '/api/plugins/install',
      { url: receiverOffer.download_url, sha256: receiverOffer.sha256 },
      expect.anything(),
    );
    expect(field('Name')).toHaveValue('Demo Receiver');
  });

  it('installs nothing when the user declines', async () => {
    const hub = open();
    await click('Find plugins in the repositories');
    await userEvent.click(await screen.findByRole('button', { name: /^Demo Receiver/ }));
    await click('Cancel');

    expect(hub.http.post).not.toHaveBeenCalled();
    expect(
      screen.getByRole('heading', { name: 'How does the Hub control it?' }),
    ).toBeInTheDocument();
  });

  it('makes a Combined device of the transports and plugins ticked', async () => {
    const hub = open();
    await click(/^Combined/);
    await userEvent.type(field('Name'), 'TV');
    await userEvent.type(field('Manufacturer'), 'LG');
    await userEvent.type(field('Model'), 'C2');
    await click('Next: Icon');
    expect(screen.getByText('Tick at least one transport.')).toBeInTheDocument();

    await click('Plugin');
    await click('IR');
    await click('Next: Icon');
    expect(screen.getByText('Pick the plugin of the plugin transport.')).toBeInTheDocument();

    await click('Demo TV');
    await userEvent.type(field('Hostname / IP Address'), '10.0.0.9');
    await click('Next: Icon');
    await click('Create device');

    await waitFor(() => expect(hub.saves).toHaveLength(1));
    expect(hub.saves[0]).toMatchObject({
      type: 'Combined',
      transports: ['plugin', 'ir'],
      plugin: 'demo-tv',
      plugins: { 'demo-tv': { host: '10.0.0.9' } },
    });
  });

  it('sends no device whose plugin was removed since it was ticked', async () => {
    const hub = open({}, fakeHub({ dropTvOnInstall: true }));
    await click(/^Combined/);
    await userEvent.type(field('Name'), 'TV');
    await userEvent.type(field('Manufacturer'), 'LG');
    await userEvent.type(field('Model'), 'C2');
    await click('Plugin');
    await click('Demo TV');
    await click('Find plugins in the repositories');
    await click('Install Demo Receiver');
    await userEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Install' }),
    );
    await screen.findByRole('button', { name: 'Demo Receiver', pressed: true });
    await click('Next: Icon');
    await click('Create device');

    expect(
      await screen.findByText(
        'The plugin demo-tv is no longer installed on the Hub: the device was not sent.',
      ),
    ).toBeInTheDocument();
    expect(hub.saves).toEqual([]);

    // Its chip is gone: the device goes on with the plugin left.
    await click('Create device');
    await waitFor(() => expect(hub.saves).toHaveLength(1));
    expect(hub.saves[0]).toMatchObject({ plugin: 'demo-receiver', transports: ['plugin'] });
  });

  it('installs a plugin for a Combined device’s plugin transport, and ticks it', async () => {
    const hub = open();
    await click(/^Combined/);
    await click('Plugin');
    await click('Find plugins in the repositories');
    await click('Install Demo Receiver');
    await click('Cancel');
    expect(hub.http.post).not.toHaveBeenCalled();

    await click('Install Demo Receiver');
    await userEvent.click(
      within(screen.getByRole('dialog')).getByRole('button', { name: 'Install' }),
    );

    expect(
      await screen.findByRole('button', { name: 'Demo Receiver', pressed: true }),
    ).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Install Demo Receiver' })).toBeNull();
  });

  it('creates a device from a template, installing the plugin it needs', async () => {
    const hub = open();
    await click(/^From a template/);
    await userEvent.type(await screen.findByRole('searchbox', { name: 'Search templates' }), 'avr');
    expect(screen.queryByRole('link', { name: /Kodi/ })).toBeNull();
    await click(/^Demo AVR/);

    expect(await screen.findByText('Turn on network control.')).toBeInTheDocument();
    // A device has the template's name already.
    expect(field('Name')).toHaveValue('Demo AVR 2');
    await click('Receiver plugin');
    await click('Create device');
    expect(screen.getByText('Fill this in.')).toBeInTheDocument();
    expect(hub.saves).toEqual([]);

    await userEvent.type(field('IP address (required)'), 'http://10.0.0.5/');
    await click('Create device');
    await userEvent.click(
      within(await screen.findByRole('dialog')).getByRole('button', { name: 'Install' }),
    );

    await waitFor(() => expect(hub.saves).toHaveLength(1));
    expect(hub.saves[0]).toMatchObject({
      name: 'Demo AVR 2',
      type: 'Combined',
      transports: ['tcp', 'plugin'],
      tcp: { netHost: '10.0.0.5', netPort: 23 },
      plugin: 'demo-receiver',
      config: { host: '10.0.0.5' },
    });
  });

  it('refuses a template device’s name the Hub would cut', async () => {
    const hub = open();
    await click(/^From a template/);
    await click(/^Demo AVR/);
    await userEvent.clear(await screen.findByRole('textbox', { name: 'Name' }));
    await userEvent.click(field('Name'));
    await userEvent.paste('a'.repeat(256));
    await userEvent.type(field('IP address (required)'), '10.0.0.5');
    await click('Create device');

    expect(field('Name')).toHaveAccessibleDescription(
      'Shorten the name: the Hub keeps up to 255 bytes.',
    );
    expect(hub.saves).toEqual([]);
  });

  it('gives a template device its unique default name when the field is emptied', async () => {
    const hub = open();
    await click(/^From a template/);
    await click(/^Demo AVR/);
    await userEvent.clear(await screen.findByRole('textbox', { name: 'Name' }));
    // The emptied field shows the name the device gets.
    expect(field('Name')).toHaveAttribute('placeholder', 'Demo AVR 2');
    await userEvent.type(field('IP address (required)'), '10.0.0.5');
    await click('Create device');

    await waitFor(() => expect(hub.saves).toHaveLength(1));
    expect(hub.saves[0].name).toBe('Demo AVR 2');
  });

  it('refuses a template’s default name the Hub would cut when the field is emptied', async () => {
    const hub = open({}, fakeHub(), templateCatalog({ name: 'x'.repeat(256) }));
    await click(/^From a template/);
    await click(/^Demo AVR/);
    await userEvent.clear(await screen.findByRole('textbox', { name: 'Name' }));
    await userEvent.type(field('IP address (required)'), '10.0.0.5');
    await click('Create device');

    expect(field('Name')).toHaveAccessibleDescription(
      'Shorten the name: the Hub keeps up to 255 bytes.',
    );
    expect(hub.saves).toEqual([]);
  });

  it('sends no template device when the plugin it needs is not installed', async () => {
    const hub = open();
    await click(/^From a template/);
    await click(/^Demo AVR/);
    await userEvent.type(
      await screen.findByRole('textbox', { name: 'IP address (required)' }),
      '10.0.0.5',
    );
    await click('Receiver plugin');
    await click('Create device');
    await userEvent.click(
      within(await screen.findByRole('dialog')).getByRole('button', { name: 'Cancel' }),
    );

    expect(hub.http.post).not.toHaveBeenCalled();
    expect(screen.getByRole('button', { name: 'Create device' })).toBeEnabled();
  });

  it('points to Home Assistant for the devices its integration exports', async () => {
    open();

    const row = await screen.findByRole('link', { name: /^Home Assistant/ });
    expect(row).toHaveAttribute('href', '#/settings/integrations');
    expect(row).toHaveTextContent('2 devices on this Hub');
  });
});
