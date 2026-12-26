import { fireEvent, render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { flushSync } from 'svelte';
import { beforeEach, describe, expect, it, onTestFinished, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import type { HubHttpClient } from '../../../lib/services/http';
import type { RemotePreviewModule } from '../../../lib/services/remote-renderer';
import type {
  BtStatusEvent,
  ButtonEvent,
  ConfigChangedEvent,
  ConfigFileName,
  Device,
  RemoteSlotMap,
  RfStatusEvent,
} from '../../../lib/services/types';
import { remoteConfigFixture } from '../../../test/fixtures/rfRemoteConfig';
import { rfStatusFixture } from '../../../test/fixtures/rfStatus';
import { holdNextCall } from '../../../test/mock-hub-http';
import { pickCommand } from '../../../test/pick-command';
import RemoteButtonsScreen from './RemoteButtonsScreen.svelte';

const devices = [
  { id: '1', name: 'TV', commands: ['Mute', 'PowerOff', 'Up', 'Down', 'OK', 'VolumeUp'] },
  { id: '2', name: 'Amp', commands: ['VolumeUp', 'VolumeDown', 'Mute'] },
  {
    id: '3',
    name: 'Projector',
    commands: [
      { id: 'c1', name: 'PowerOn', transport: 'plugin', plugin: 'epson' },
      { id: 'c2', name: 'PowerOn', transport: 'ir' },
    ],
  },
] as unknown as Device[];
const activities = [
  { id: '100', name: 'Watch TV', deviceIds: ['1'], startSequence: [], stopSequence: [] },
];
const tvMute = { type: 'command', action: 'device_cmd', deviceId: '1', command: 'Mute' };
const ampMute = { type: 'command', action: 'device_cmd', deviceId: '2', command: 'Mute' };

function setup({
  slot = '1',
  activity = undefined as string | undefined,
  map = { activities: { '-1': { VolumeMute: ampMute } } } as Partial<RemoteSlotMap> | Error,
  config = {} as Record<string, unknown>,
  rfStatus = rfStatusFixture as RfStatusEvent | null,
  btStatus = null as BtStatusEvent | null,
  expanded = false,
  layouts = {} as Record<string, unknown> | Error,
  inventory = { devices, error: null } as { devices: Device[] | null; error: unknown },
} = {}) {
  // What the Hub stores: a test changes it to what a save or a copy writes.
  const hubMap = { current: map };
  const posts: { path: string; body: unknown }[] = [];
  const http = {
    baseUrl: 'http://hub.test',
    get: vi.fn(async (path: string) => {
      if (path.startsWith('/api/rf-mapping')) {
        if (hubMap.current instanceof Error) throw hubMap.current;
        return structuredClone(hubMap.current);
      }
      if (path === '/api/activities') return { activities };
      if (path === '/api/devices') return { devices };
      if (path.startsWith('/api/rf/remote-config')) return config;
      if (path === '/api/rf/status') return rfStatus;
      if (path === '/api/ui-remote-layout') {
        if (layouts instanceof Error) throw layouts;
        return { layouts };
      }
      throw new Error(`unexpected GET ${path}`);
    }),
    post: vi.fn(async (path: string, body: unknown) => {
      posts.push({ path, body });
      return { ok: true };
    }),
  };
  const hub = $state({
    rfStatus,
    btStatus,
    configChanged: null as ConfigChangedEvent | null,
    staleFiles: [] as ConfigFileName[],
    markFresh: vi.fn(),
    lastButton: null as ButtonEvent | null,
  });
  const snackbar = { show: vi.fn() };
  const loadRenderer = vi.fn();
  const router = createRouter();
  const { rerender } = render(RemoteButtonsScreen, {
    props: {
      params: { slot, ...(activity && { activity }) },
      http: http as unknown as HubHttpClient,
      hub,
      inventory: { ...inventory, follow: () => undefined },
      snackbar,
      loadRenderer,
      expanded: { current: expanded },
    },
    context: routerContext(router),
  });
  return { http, posts, hub, snackbar, loadRenderer, hubMap, router, rerender };
}

const key = (name: string) => screen.getByRole('button', { name: new RegExp(`^${name}:`) });
const save = () => screen.getByRole('button', { name: 'Save to the Hub' });
const ready = () => screen.findByRole('group', { name: 'Remote keys' });

async function unbind(name: string): Promise<void> {
  await userEvent.click(key(name));
  const editor = await screen.findByRole('dialog');
  await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'none');
  await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
}

async function pickActivity(name: string): Promise<void> {
  await userEvent.selectOptions(screen.getByLabelText('Activity'), name);
}

describe('RemoteButtonsScreen', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it.each([
    ['elite', 'Plug 1', 'Light 2'],
    ['companion', 'Light 2', 'Plug 1'],
  ])('names Ha2 and Ha3 as the %s sends them', async (model, ha2, ha3) => {
    const slots = rfStatusFixture.slots!.map((slot) =>
      slot.slot === 1 ? { ...slot, model, has_screen: model === 'elite' } : slot,
    );
    setup({
      map: { activities: { '-1': { Ha2: tvMute, Ha3: ampMute } } },
      rfStatus: { ...rfStatusFixture, slots } as RfStatusEvent,
    });
    await ready();

    expect(key(ha2)).toHaveAccessibleName(`${ha2}: TV › Mute (Set here)`);
    expect(key(ha3)).toHaveAccessibleName(`${ha3}: Amp › Mute (Set here)`);
    await userEvent.click(key(ha2));
    expect(screen.getByRole('heading', { name: ha2 })).toBeVisible();
  });

  it('shows each key with what it does and where that comes from', async () => {
    setup();
    await ready();

    // Off / Idle is the fallback entry: its own bindings.
    expect(key('Mute')).toHaveAccessibleName('Mute: Amp › Mute (Set here)');
    await pickActivity('Watch TV');
    expect(key('Mute')).toHaveAccessibleName('Mute: Amp › Mute (Inherited)');
    expect(key('Off')).toHaveAccessibleName('Off: Ends the activity (Fixed)');
    // A touch remote ends the activity itself: Off opens no editor.
    await userEvent.click(key('Off'));
    expect(screen.queryByRole('dialog')).toBeNull();
    expect(save()).toBeDisabled();
  });

  it('opens on the activity the address names, as an activity’s Buttons entry asks', async () => {
    setup({
      activity: '100',
      map: { activities: { '-1': { VolumeMute: ampMute }, '100': { VolumeMute: tvMute } } },
    });
    await ready();

    expect(screen.getByLabelText('Activity')).toHaveDisplayValue('Watch TV');
    expect(key('Mute')).toHaveAccessibleName('Mute: TV › Mute (Set here)');
  });

  it('has a tab per paired remote, which keeps the activity, and Back leaves them all', async () => {
    const { router } = setup({ activity: '100' });
    const navigate = vi.spyOn(router, 'navigate').mockResolvedValue();
    await ready();
    const inPlace = { replace: true, keepFocus: true };
    const tabs = within(screen.getByRole('tablist', { name: 'Remotes' }));
    expect(tabs.getAllByRole('tab').map((tab) => tab.textContent?.trim())).toEqual([
      'Ultimate',
      'Companion',
    ]);

    await userEvent.click(tabs.getByRole('tab', { name: 'Companion' }));
    expect(navigate).toHaveBeenCalledWith('/settings/remotes/2/buttons/100', inPlace);

    await pickActivity('Off / Idle (Default)');
    await userEvent.click(tabs.getByRole('tab', { name: 'Companion' }));
    expect(navigate).toHaveBeenLastCalledWith('/settings/remotes/2/buttons', inPlace);
  });

  it('gives the Bluetooth remote a tab, and two remotes of one model their slot', async () => {
    const [ultimate] = rfStatusFixture.slots;
    const slots = [ultimate!, { ...ultimate!, slot: 4 }];
    const btStatus = { remote: { addr: 'AA:BB:CC:DD:EE:01' } } as BtStatusEvent;
    const { router } = setup({
      activity: '100',
      rfStatus: { ...rfStatusFixture, slots } as RfStatusEvent,
      btStatus,
    });
    const navigate = vi.spyOn(router, 'navigate').mockResolvedValue();
    await ready();

    expect(screen.getByRole('tab', { name: 'Ultimate · Slot 1' })).toBeTruthy();
    expect(screen.getByRole('tab', { name: 'Ultimate · Slot 4' })).toBeTruthy();
    await userEvent.click(screen.getByRole('tab', { name: 'Bluetooth remote' }));
    expect(navigate).toHaveBeenCalledWith('/settings/remotes/b25/buttons/100', {
      replace: true,
      keepFocus: false,
    });
  });

  it('asks before another remote’s tab drops unsaved changes', async () => {
    const { router } = setup();
    await ready();
    await unbind('Mute');

    await userEvent.click(screen.getByRole('tab', { name: 'Companion' }));
    expect(router.leavePending).toBe(true);
    router.cancelLeave();
    expect(key('Mute')).toHaveAccessibleName('Mute: Unmapped (Unbound)');
  });

  it('puts the settings in a tab of their own on a phone, and keeps the key shown', async () => {
    setup({ config: remoteConfigFixture });
    await ready();
    await userEvent.click(key('Off'));
    expect(screen.queryByRole('region', { name: 'Remote settings' })).toBeNull();

    await userEvent.click(screen.getByRole('tab', { name: 'Settings' }));
    expect(screen.getByRole('region', { name: 'Remote settings' })).toBeTruthy();
    expect(screen.queryByRole('group', { name: 'Remote keys' })).toBeNull();

    await userEvent.click(screen.getByRole('tab', { name: 'Buttons' }));
    expect(screen.getByRole('heading', { name: 'Off' })).toBeTruthy();
  });

  it('saves the keys and the settings together', async () => {
    const { posts, snackbar } = setup({ config: remoteConfigFixture, expanded: true });
    await ready();
    await unbind('Mute');
    await userEvent.click(screen.getByRole('button', { name: 'Brighter' }));

    await userEvent.click(save());
    expect(posts.map(({ path }) => path)).toEqual([
      '/api/rf-mapping-save?slot=1',
      '/api/rf/remote-config?slot=1',
    ]);
    expect(snackbar.show).toHaveBeenCalledExactlyOnceWith(
      'Saved. A remote that is asleep gets the settings when it wakes.',
    );
  });

  it.each([
    ['/api/rf-mapping-save', 'The Hub did not save the key map: Refused'],
    ['/api/rf/remote-config', 'The settings were not saved: Refused'],
  ])('keeps only what the Hub refused on %s, and says which', async (refused, message) => {
    const { http, posts, snackbar } = setup({ config: remoteConfigFixture, expanded: true });
    const post = http.post.getMockImplementation()!;
    http.post.mockImplementation(async (path, body) => {
      if (path.startsWith(refused)) throw new Error('Refused');
      return post(path, body);
    });
    await ready();
    await unbind('Mute');
    await userEvent.click(screen.getByRole('button', { name: 'Brighter' }));

    await userEvent.click(save());
    expect(snackbar.show).toHaveBeenCalledExactlyOnceWith(message, { duration: 8000 });
    expect(posts).toHaveLength(1);
    await waitFor(() => expect(save()).toBeEnabled());

    // The next save sends the refused one alone.
    http.post.mockImplementation(post);
    await userEvent.click(save());
    expect(posts).toHaveLength(2);
    expect(posts[1]!.path).toContain(refused);
  });

  it('keeps unsaved settings when the map changes on the Hub, and Revert brings both back', async () => {
    const { hub, hubMap } = setup({ config: remoteConfigFixture, expanded: true });
    await ready();
    await userEvent.click(screen.getByRole('button', { name: 'Brighter' }));
    hubMap.current = { activities: { '-1': { VolumeMute: tvMute } } };
    hub.configChanged = { type: 'config_changed', files: ['remote_map'], seq: 2, ts: 2 };

    await waitFor(() => expect(key('Mute')).toHaveAccessibleName('Mute: TV › Mute (Set here)'));
    expect(screen.getByRole('spinbutton', { name: 'Brightness' })).toHaveValue(4);

    await unbind('Mute');
    await userEvent.click(screen.getByRole('button', { name: 'Revert' }));
    expect(key('Mute')).toHaveAccessibleName('Mute: TV › Mute (Set here)');
    expect(screen.getByRole('spinbutton', { name: 'Brightness' })).toHaveValue(3);
    expect(save()).toBeDisabled();
  });

  it('follows the address when only its activity changes', async () => {
    const { rerender } = setup({ activity: '100' });
    await ready();
    expect(screen.getByLabelText('Activity')).toHaveDisplayValue('Watch TV');

    await rerender({ params: { slot: '1', activity: '-1' } });
    expect(screen.getByLabelText('Activity')).toHaveDisplayValue('Off / Idle (Default)');
    await rerender({ params: { slot: '1', activity: '100' } });
    expect(screen.getByLabelText('Activity')).toHaveDisplayValue('Watch TV');
    await rerender({ params: { slot: '1', activity: '999' } });
    expect(screen.getByLabelText('Activity')).toHaveDisplayValue('Off / Idle (Default)');
  });

  it('opens on Off for an activity the Hub no longer has', async () => {
    setup({ activity: '999' });
    await ready();

    expect(screen.getByLabelText('Activity')).toHaveDisplayValue('Off / Idle (Default)');
  });

  it('binds a key in an activity, saves the map and shows what the Hub stored', async () => {
    const stored = {
      activities: { '-1': { VolumeMute: ampMute }, '100': { VolumeMute: tvMute } },
      devices: {},
      layers: {},
    };
    const { posts, hubMap, snackbar } = setup();
    await ready();
    hubMap.current = stored;
    await pickActivity('Watch TV');

    await userEvent.click(key('Mute'));
    const editor = await screen.findByRole('dialog', { name: /Mute/ });
    await pickCommand(editor, 'Mute', { device: 'TV' });
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(key('Mute')).toHaveAccessibleName('Mute: TV › Mute (Set here)');

    await userEvent.click(save());
    expect(posts).toEqual([{ path: '/api/rf-mapping-save?slot=1', body: stored }]);
    expect(snackbar.show).toHaveBeenCalledWith('Remote map saved to Hub.');
    await waitFor(() => expect(save()).toBeDisabled());
  });

  it("overrides an inherited key with nothing, then gives it back the default's", async () => {
    setup();
    await ready();
    await pickActivity('Watch TV');

    await userEvent.click(key('Mute'));
    let editor = await screen.findByRole('dialog');
    await userEvent.selectOptions(
      within(editor).getByLabelText('Action type'),
      'Nothing (instead of Amp › Mute)',
    );
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(screen.getByText('Nothing: the inherited binding is not used.')).toBeTruthy();

    await userEvent.click(screen.getByRole('button', { name: 'Edit key' }));
    editor = await screen.findByRole('dialog');
    await userEvent.click(within(editor).getByRole('button', { name: 'Remove the binding' }));
    expect(key('Mute')).toHaveAccessibleName('Mute: Amp › Mute (Inherited)');
    // Back to what the Hub stores: nothing to save.
    expect(save()).toBeDisabled();
  });

  it("shows a home control key on a device's page as the activity has it, and None quiets it there", async () => {
    const activities = { '-1': { Ha1: ampMute, Ha4: { action: 'activity_stop' } } };
    const { posts, hubMap } = setup({ map: { activities } as Partial<RemoteSlotMap> });
    await ready();
    await userEvent.click(screen.getByRole('tab', { name: 'Device' }));
    expect(screen.getByLabelText('Device')).toHaveDisplayValue('TV');
    expect(key('Light 1')).toHaveAccessibleName('Light 1: Amp › Mute (Inherited)');

    // The editor names the Amp's command, not the TV's in its place.
    await userEvent.click(key('Light 1'));
    expect(screen.getByText(/shown here for Off \/ Idle \(Default\)/)).toBeTruthy();
    let editor = await screen.findByRole('dialog');
    expect(within(editor).getByLabelText('Command')).toHaveTextContent('Amp › Mute');
    await userEvent.selectOptions(
      within(editor).getByLabelText('Action type'),
      'Nothing (instead of Amp › Mute)',
    );
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(key('Light 1')).toHaveAccessibleName(/\(Set here\)$/);

    // An action a page's key is not offered is still shown as what the key does.
    await userEvent.click(key('Plug 2'));
    editor = await screen.findByRole('dialog');
    expect(within(editor).getByLabelText('Action type')).toHaveValue('activity_stop');
    await userEvent.click(within(editor).getByRole('button', { name: 'Close' }));

    const stored = { activities, devices: { '1': { Ha1: { type: 'none', action: 'none' } } } };
    hubMap.current = stored as unknown as Partial<RemoteSlotMap>;
    await userEvent.click(save());
    await waitFor(() => expect(posts).toHaveLength(1));
    expect(posts[0]!.body).toMatchObject(stored);

    await userEvent.click(key('Light 1'));
    editor = await screen.findByRole('dialog');
    await userEvent.click(within(editor).getByRole('button', { name: 'Remove the binding' }));
    expect(key('Light 1')).toHaveAccessibleName('Light 1: Amp › Mute (Inherited)');
  });

  it("gives a home control key any device's command on a device's page, and shows what it sends", async () => {
    const activities = { '-1': { Ha1: ampMute, Ha3: ampMute } };
    const { posts } = setup({ map: { activities } as Partial<RemoteSlotMap> });
    await ready();
    await userEvent.click(screen.getByRole('tab', { name: 'Device' }));

    // Another command of the inherited one's device
    await userEvent.click(key('Light 1'));
    let editor = await screen.findByRole('dialog');
    await pickCommand(editor, 'VolumeUp', { device: 'Amp' });
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(key('Light 1')).toHaveAccessibleName('Light 1: Amp › VolumeUp (Set here)');

    // A long press added, the inherited press left as it is
    await userEvent.click(key('Light 2'));
    editor = await screen.findByRole('dialog');
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'Device command');
    await pickCommand(editor, 'Mute', { device: 'TV' });
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(key('Light 2')).toHaveAccessibleName(
      'Light 2: Amp › Mute · Long press: TV › Mute (Set here)',
    );

    await userEvent.click(save());
    await waitFor(() => expect(posts).toHaveLength(1));
    expect(posts[0]!.body).toMatchObject({
      devices: {
        '1': {
          Ha1: { deviceId: '2', command: 'VolumeUp' },
          Ha3: { deviceId: '2', command: 'Mute', longPress: { deviceId: '1', command: 'Mute' } },
        },
      },
    });
  });

  it("offers any other key on a device's page that device's commands only", async () => {
    setup({});
    await ready();
    await userEvent.click(screen.getByRole('tab', { name: 'Device' }));
    await userEvent.click(key('Guide'));
    const editor = await screen.findByRole('dialog');
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'Device command');
    await userEvent.click(within(editor).getByLabelText('Command'));
    const picker = (await screen.findAllByRole('dialog')).at(-1)!;
    expect(within(picker).queryByText('Amp')).toBeNull();
  });

  it('saves a key opened and left as it was, as it was stored', async () => {
    const older = { action: 'device_cmd', deviceId: '2', command: 'Mute' };
    const start = { type: 'change_activity', targetActivity: '100' };
    const { posts } = setup({ map: { activities: { '-1': { VolumeMute: older, Guide: start } } } });
    await ready();

    await userEvent.click(key('Mute'));
    let editor = await screen.findByRole('dialog', { name: /Mute/ });
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(save()).toBeDisabled();

    // An older action name is read as the kind it is, and kept through a long press set.
    await userEvent.click(key('Guide'));
    editor = await screen.findByRole('dialog', { name: /Guide/ });
    expect(within(editor).getByLabelText('Action type')).toHaveValue('activity_start');
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'help');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      activities: { '-1': { Guide: { ...start, longPress: { type: 'help', action: 'help' } } } },
    });
  });

  it('binds the command of the transport picked among same-named ones', async () => {
    const onIr = { action: 'device_cmd', deviceId: '3', command: 'PowerOn', commandId: 'c2' };
    const { posts } = setup({
      map: { activities: { '-1': { VolumeMute: ampMute, Guide: onIr } } },
    });
    await ready();

    await userEvent.click(key('Guide'));
    let editor = await screen.findByRole('dialog', { name: /Guide/ });
    expect(within(editor).getByLabelText('Command')).toHaveTextContent('Projector › PowerOn IR');
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(save()).toBeDisabled();

    await userEvent.click(key('Mute'));
    editor = await screen.findByRole('dialog', { name: /Mute/ });
    await pickCommand(editor, 'PowerOn IR', { device: 'Projector' });
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      activities: {
        '-1': { VolumeMute: { command: 'PowerOn', commandId: 'c2', transport: 'ir' } },
      },
    });
  });

  it('keeps a stored script the Hub does not run, until the key is changed', async () => {
    const script = { type: 'script', action: 'script', script: 'KEY Mute' };
    const { posts } = setup({
      map: { activities: { '-1': { VolumeMute: ampMute, Guide: script } } },
    });
    await ready();

    await userEvent.click(key('Guide'));
    let editor = await screen.findByRole('dialog', { name: /Guide/ });
    expect(
      within(editor).getByText(/Stored script: KEY Mute\. The Hub does not run scripts/),
    ).toBeTruthy();
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    await userEvent.click(key('Mute'));
    editor = await screen.findByRole('dialog', { name: /Mute/ });
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'none');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));

    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({ activities: { '-1': { Guide: script } } });
  });

  it('keeps unsaved changes through a change on the Hub, and Revert restores the stored map', async () => {
    const { hub, http } = setup();
    await ready();
    await userEvent.click(key('Mute'));
    const editor = await screen.findByRole('dialog');
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'none');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(save()).toBeEnabled();

    const reads = http.get.mock.calls.length;
    hub.configChanged = { type: 'config_changed', files: ['remote_map'], seq: 2, ts: 2 };
    expect(await screen.findByText(/The key map changed on the Hub/)).toBeTruthy();
    expect(http.get.mock.calls.length).toBe(reads);
    expect(key('Mute')).toHaveAccessibleName('Mute: Unmapped (Unbound)');

    await userEvent.click(screen.getByRole('button', { name: 'Revert' }));
    expect(key('Mute')).toHaveAccessibleName('Mute: Amp › Mute (Set here)');
    // Clean again: the waiting reload runs by itself.
    await waitFor(() => expect(http.get.mock.calls.length).toBeGreaterThan(reads));
  });

  it('keeps a key changed while a change on the Hub is read (UI_INVENTORY 19.04)', async () => {
    const { hub, http, hubMap } = setup();
    await ready();
    const release = holdNextCall(http.get);
    hubMap.current = { activities: { '-1': { VolumeMute: tvMute } } };
    hub.configChanged = { type: 'config_changed', files: ['remote_map'], seq: 2, ts: 2 };
    flushSync();

    await userEvent.click(key('Mute'));
    const editor = await screen.findByRole('dialog');
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'none');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    release();

    expect(await screen.findByText(/The key map changed on the Hub/)).toBeTruthy();
    expect(key('Mute')).toHaveAccessibleName('Mute: Unmapped (Unbound)');
    // Reload drops the change made here for the Hub's map.
    await userEvent.click(screen.getByRole('button', { name: 'Reload' }));
    await waitFor(() => expect(key('Mute')).toHaveAccessibleName('Mute: TV › Mute (Set here)'));
  });

  it('keeps a key changed while a change on the Hub is read, when that read fails', async () => {
    const { hub, http } = setup();
    await ready();
    const release = holdNextCall(http.get, new Error('Hub unreachable'));
    hub.configChanged = { type: 'config_changed', files: ['remote_map'], seq: 2, ts: 2 };
    flushSync();

    await userEvent.click(key('Mute'));
    const editor = await screen.findByRole('dialog');
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'none');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    release();

    expect(await screen.findByText(/The key map changed on the Hub/)).toBeTruthy();
    expect(screen.queryByText(/Hub unreachable/)).toBeNull();
    expect(key('Mute')).toHaveAccessibleName('Mute: Unmapped (Unbound)');
    expect(save()).toBeEnabled();
  });

  it('keeps setup guidance off an unpaired slot', async () => {
    setup({ slot: '3', map: {} });
    await ready();
    expect(screen.queryByText(/No buttons assigned/)).toBeNull();
    expect(screen.getByRole('button', { name: 'Copy from' }).closest('.banner')).toBeNull();
    expect(screen.getByRole('button', { name: 'Copy from' })).toBeEnabled();
  });

  it('guides a single remote to the editor and keeps manual copy in the toolbar', async () => {
    setup({ map: {}, rfStatus: { ...rfStatusFixture, slots: rfStatusFixture.slots.slice(0, 1) } });
    await ready();
    await screen.findByText('No buttons assigned. Assign buttons below.');
    expect(screen.getByRole('button', { name: 'Copy from' }).closest('.banner')).toBeNull();
  });

  it('keeps the prompt away while the last binding is removed and saved', async () => {
    const { http } = setup();
    await ready();
    await userEvent.click(key('Mute'));
    const editor = await screen.findByRole('dialog');
    await userEvent.click(within(editor).getByRole('button', { name: 'Remove the binding' }));
    expect(save()).toBeEnabled();
    const copy = () => screen.getByRole('button', { name: 'Copy from' });
    expect(copy().closest('.banner')).toBeNull();
    let finish!: () => void;
    // Once the save succeeds, the draft is clean but the read-back is still pending.
    http.get.mockImplementationOnce(
      () =>
        new Promise((done) => {
          finish = () => done({ activities: {} });
        }),
    );
    await userEvent.click(save());
    expect(copy()).toBeDisabled();
    expect(screen.queryByText(/No buttons assigned/)).toBeNull();
    finish();
    await screen.findByText(/No buttons assigned/);
    expect(copy().closest('.banner')).toBeTruthy();
  });

  it('offers copying on an empty map without writing until the user confirms', async () => {
    const { posts } = setup({ map: { ok: true, mappings: [] } });
    await ready();
    expect((await screen.findAllByText(/No buttons assigned/)).length).toBeGreaterThan(0);
    await userEvent.click(screen.getByRole('button', { name: 'Copy from' }));
    expect(await screen.findByRole('dialog', { name: 'Copy to slot 1' })).toBeTruthy();
    expect(posts).toEqual([]);
  });

  it('lights and selects the key pressed on the physical remote', async () => {
    const { hub } = setup();
    await ready();
    expect(screen.getByText('Press a key on the remote to find it here.')).toBeTruthy();

    // A command a client sent gives a button event too: it is not a key of the remote.
    hub.lastButton = {
      type: 'button',
      seq: 3,
      button: 'VolumeMute',
      action: 'press',
      source: 'api',
    };
    await Promise.resolve();
    expect(key('Mute')).not.toHaveClass('pressed');

    hub.lastButton = {
      type: 'button',
      seq: 4,
      slot: 2,
      button: 'VolumeMute',
      action: 'press',
      source: 'remote_rf',
    };
    await Promise.resolve();
    expect(key('Mute')).not.toHaveClass('pressed');

    hub.lastButton = {
      type: 'button',
      seq: 5,
      slot: 1,
      button: 'VolumeMute',
      action: 'press',
      source: 'remote_rf',
    };
    await waitFor(() => expect(key('Mute')).toHaveClass('pressed'));
    expect(key('Mute')).toHaveAttribute('aria-pressed', 'true');
    expect(
      screen.getByText('Last pressed on the remote: Mute: Amp › Mute (Set here)'),
    ).toBeTruthy();
    // Selecting it opens no editor: the key's panel shows what it does.
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  const pressed = (button: string, slot = 1, seq = 9): ButtonEvent => ({
    type: 'button',
    seq,
    slot,
    button,
    action: 'press',
    source: 'remote_rf',
  });

  const withGestures: RfStatusEvent = {
    ...rfStatusFixture,
    slots: rfStatusFixture.slots.map((slot) =>
      slot.slot === 1 ? { ...slot, gestures: true } : slot,
    ),
  };

  it('keeps the selection while a key is edited, and lights the pressed one', async () => {
    const { hub } = setup();
    await ready();
    await userEvent.click(key('Guide'));
    const editor = await screen.findByRole('dialog', { name: /Guide/ });
    hub.lastButton = pressed('VolumeMute');

    const named = (name: string) =>
      screen.getByRole('button', { name: new RegExp(`^${name}:`), hidden: true });
    await waitFor(() => expect(named('Mute')).toHaveClass('pressed'));
    expect(named('Guide')).toHaveClass('selected');
    expect(named('Mute')).not.toHaveClass('selected');
    expect(screen.getByText(/^Last pressed on the remote: Mute:/)).toBeInTheDocument();
    expect(editor).toBeVisible();
  });

  it('leaves a name no picture draws alone, as a held on-screen button sends', async () => {
    const { hub } = setup();
    await ready();
    hub.lastButton = pressed('InputHdmi1');
    await Promise.resolve();
    expect(screen.getByText('Press a key on the remote to find it here.')).toBeVisible();
    expect(screen.queryByText(/InputHdmi1/)).toBeNull();
  });

  /** The state before any press: the hint, and the first key selected. */
  async function expectNoPress(): Promise<void> {
    await Promise.resolve();
    expect(screen.getByText('Press a key on the remote to find it here.')).toBeVisible();
    expect(key('OK')).toHaveClass('selected');
  }

  it.each(['Number1', 'SwipeUp'])(
    'leaves %s alone in Off, where the page shows no such key',
    async (button) => {
      const { hub } = setup({ rfStatus: withGestures });
      await ready();
      hub.lastButton = pressed(button);
      await expectNoPress();
    },
  );

  it('leaves a swipe alone on a remote without a gesture screen', async () => {
    const { hub } = setup();
    await ready();
    await pickActivity('Watch TV');
    hub.lastButton = pressed('SwipeUp');
    await expectNoPress();
  });

  it("leaves a typing key's name alone on a remote without those keys", async () => {
    const { hub } = setup();
    await ready();
    hub.lastButton = pressed('KeyA');
    await expectNoPress();
  });

  it('lights and selects a key of the gesture screen in an activity', async () => {
    const { hub } = setup({ rfStatus: withGestures });
    await ready();
    await pickActivity('Watch TV');
    hub.lastButton = pressed('SwipeUp');
    await waitFor(() => expect(key('Swipe up')).toHaveClass('pressed'));
    expect(key('Swipe up')).toHaveClass('selected');
  });

  it('keeps the selection while a preset sheet is open', async () => {
    const { hub } = setup();
    await ready();
    await userEvent.click(
      screen.getByRole('button', { name: 'Navigation and volume from a device' }),
    );
    await screen.findByRole('dialog');
    hub.lastButton = pressed('VolumeMute');
    const named = (name: string) =>
      screen.getByRole('button', { name: new RegExp(`^${name}:`), hidden: true });
    await waitFor(() => expect(named('Mute')).toHaveClass('pressed'));
    expect(named('OK')).toHaveClass('selected');
    expect(named('Mute')).not.toHaveClass('selected');
  });

  it('announces a press once, not again when the context changes', async () => {
    const { hub } = setup();
    await ready();
    hub.lastButton = pressed('VolumeMute');
    const line = 'Last pressed on the remote: Mute: Amp › Mute (Set here)';
    expect(await screen.findByText(line)).toBeVisible();
    await pickActivity('Watch TV');
    expect(key('Mute')).toHaveAccessibleName('Mute: Amp › Mute (Inherited)');
    expect(screen.getByText(line)).toBeVisible();
  });

  it('asks for no key press on an empty slot', async () => {
    setup({ slot: '3' });
    await ready();
    expect(screen.queryByText('Press a key on the remote to find it here.')).toBeNull();
  });

  it('lights a key of the number pad', async () => {
    const { hub } = setup();
    await ready();
    await pickActivity('Watch TV');
    hub.lastButton = pressed('Number1');
    const pad = within(screen.getByRole('group', { name: 'Number pad' }));
    await waitFor(() =>
      expect(pad.getByRole('button', { name: /^Number 1:/ })).toHaveClass('pressed'),
    );
  });

  it("lights a Smart Keyboard's typing key", async () => {
    const slots = rfStatusFixture.slots.map((slot) =>
      slot.slot === 2 ? { ...slot, model: 'smart_keyboard' } : slot,
    );
    const { hub } = setup({ slot: '2', rfStatus: { ...rfStatusFixture, slots } });
    await ready();
    hub.lastButton = pressed('KeyA', 2);
    const typing = within(screen.getByRole('group', { name: 'Keyboard' }));
    await waitFor(() =>
      expect(typing.getByRole('button', { name: /^Letter A:/ })).toHaveClass('pressed'),
    );
  });

  async function copySheet(slot = '1') {
    await ready();
    await userEvent.click(screen.getByRole('button', { name: 'Copy from' }));
    return within(await screen.findByRole('dialog', { name: 'Copy to slot ' + slot }));
  }

  it.each([
    ['empty', '1', { activities: {} }],
    ['device only', '2', { devices: { '1': { VolumeMute: tvMute } } }],
    ['screen only', '2', { activities: { '7': { Tap: tvMute } } }],
    ['failed', '1', new Error('offline')],
  ] as const)('blocks a %s source before replacing buttons', async (_, slot, source) => {
    const { hubMap, posts } = setup({ slot });
    const sheet = await copySheet(slot);
    hubMap.current = source;
    await userEvent.click(sheet.getByRole('button', { name: 'Copy' }));
    expect(
      await sheet.findByText(source instanceof Error ? /offline/ : /Nothing copied/),
    ).toBeVisible();
    expect(posts).toEqual([]);
  });

  it.each(['slot', 'hub', 'close'])('cancels the source read on %s change', async (change) => {
    const { http, posts, rerender } = setup();
    const sheet = await copySheet();
    let finish!: () => void;
    const pending = new Promise<void>((resolve) => {
      finish = resolve;
    });
    http.get.mockImplementationOnce(async () => {
      await pending;
      return { activities: { '-1': { VolumeMute: tvMute } } };
    });
    await userEvent.click(sheet.getByRole('button', { name: 'Copy' }));
    expect(http.get).toHaveBeenCalledWith('/api/rf-mapping?slot=2');
    if (change === 'slot') await rerender({ params: { slot: '2' } });
    if (change === 'hub') http.baseUrl = 'http://other.test';
    if (change === 'close') await userEvent.click(sheet.getByRole('button', { name: 'Close' }));
    finish();
    await new Promise((resolve) => setTimeout(resolve, 0));
    expect(posts).toEqual([]);
  });

  it('copies settings alone without reading source buttons', async () => {
    const slots = rfStatusFixture.slots.map((entry) => ({
      ...rfStatusFixture.slots[0],
      slot: entry.slot,
    }));
    const { http, posts } = setup({ rfStatus: { ...rfStatusFixture, slots } });
    const sheet = await copySheet();
    await userEvent.click(sheet.getByRole('switch', { name: /Remote settings/ }));
    await userEvent.click(sheet.getByRole('switch', { name: /Key mappings/ }));
    await userEvent.click(sheet.getByRole('button', { name: 'Copy' }));
    expect(http.get).not.toHaveBeenCalledWith('/api/rf-mapping?slot=2');
    expect(posts[0]?.body).toEqual({
      copyMappings: false,
      copySettings: true,
      targetHasScreen: true,
    });
  });

  it("copies another slot's mappings to this one and shows the copy", async () => {
    const { posts, hubMap, snackbar } = setup();
    await ready();
    hubMap.current = { activities: { '-1': { VolumeMute: tvMute } } };

    await userEvent.click(screen.getByRole('button', { name: 'Copy from' }));
    const sheet = await screen.findByRole('dialog', { name: 'Copy to slot 1' });
    expect(within(sheet).getByLabelText('Copy from')).toHaveValue('2');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Copy' }));

    expect(posts).toEqual([
      {
        path: '/api/rf-mapping-copy?from=2&to=1',
        body: { copyMappings: true, copySettings: false, targetHasScreen: true },
      },
    ]);
    expect(snackbar.show).toHaveBeenCalledWith('Slot 2 copied to slot 1.');
    await waitFor(() => expect(key('Mute')).toHaveAccessibleName('Mute: TV › Mute (Set here)'));
  });

  describe('from the web remote', () => {
    const webKeys = { mute: { deviceId: '1', command: 'Mute' } };
    const layouts = { web_activity_100: { block: { keys: webKeys }, sections: [] } };
    const map = { activities: { '-1': { VolumeMute: ampMute, VolumeUp: { action: 'help' } } } };
    const fromWeb = async () => {
      const sheet = await copySheet();
      await userEvent.selectOptions(sheet.getByLabelText('Copy from'), 'Web remote · Watch TV');
      return sheet;
    };

    it('says what changes, fills the page, and Revert takes it back with nothing sent', async () => {
      const { posts, snackbar } = setup({ activity: '100', map, layouts });
      const sheet = await fromWeb();
      expect(await sheet.findByText(/keys? will change:/)).toHaveTextContent(
        '4 keys will change: Mute, Up, Down, OK',
      );
      expect(sheet.getByText(/used for something else/)).toHaveTextContent(/: Volume up$/);
      expect(sheet.queryByRole('switch')).toBeNull();

      await userEvent.click(sheet.getByRole('button', { name: 'Copy' }));
      expect(key('Mute')).toHaveAccessibleName('Mute: TV › Mute (Set here)');
      expect(snackbar.show).toHaveBeenCalledWith('4 keys copied. Save to keep them.');
      expect(posts).toEqual([]);

      await userEvent.click(screen.getByRole('button', { name: 'Revert' }));
      expect(key('Mute')).toHaveAccessibleName('Mute: Amp › Mute (Inherited)');
    });

    it('goes over the unsaved changes, which the web remote follows, and keeps them', async () => {
      setup({ activity: '100', map: { activities: { '100': { VolumeUp: ampMute } } } });
      await ready();
      await userEvent.click(key('Volume up'));
      const editor = await screen.findByRole('dialog');
      await pickCommand(editor, 'Up', { device: 'TV' });
      await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));

      const sheet = await fromWeb();
      expect(await sheet.findByText(/already sends? the same/)).toHaveTextContent('Volume up');
      await userEvent.click(sheet.getByRole('button', { name: 'Copy' }));
      expect(key('Volume up')).toHaveAccessibleName(/^Volume up: TV › Up \(Set here\)/);
    });

    it('copies nothing when the web remote cannot be read, and still offers the slots', async () => {
      setup({ activity: '100', map, layouts: new Error('offline') });
      const sheet = await fromWeb();
      expect(await sheet.findByRole('alert')).toHaveTextContent(
        'The web remote could not be read: offline',
      );
      await userEvent.click(sheet.getByRole('button', { name: 'Copy' }));
      expect(key('Mute')).toHaveAccessibleName('Mute: Amp › Mute (Inherited)');
      await userEvent.selectOptions(sheet.getByLabelText('Copy from'), '2');
      expect(sheet.queryByRole('alert')).toBeNull();
    });

    it('copies nothing when the map of another paired remote cannot be read', async () => {
      const { http } = setup({ activity: '100', map, layouts });
      await ready();
      const get = http.get.getMockImplementation()!;
      http.get.mockImplementation(async (path) => {
        if (path === '/api/rf-mapping?slot=2') throw new Error('offline');
        return get(path);
      });
      const sheet = await fromWeb();
      expect(await sheet.findByRole('alert')).toHaveTextContent(/offline/);
      expect(sheet.queryByText(/will change/)).toBeNull();
    });

    it('says why when the devices could not be read', async () => {
      const inventory = { devices: null, error: new Error('offline') };
      setup({ activity: '100', map, layouts, inventory });
      const sheet = await fromWeb();
      expect(await sheet.findByRole('alert')).toHaveTextContent(
        'The devices could not be read from the Hub: offline',
      );
    });

    it('drops the read of an earlier opening', async () => {
      const { http } = setup({ activity: '100', map, layouts });
      await ready();
      const fail = holdNextCall(http.get, new Error('offline'));
      const first = await fromWeb();
      await userEvent.click(first.getByRole('button', { name: 'Close' }));
      const sheet = await fromWeb();
      expect(await sheet.findByText(/keys? will change:/)).toBeVisible();
      fail();
      await new Promise((resolve) => setTimeout(resolve, 0));
      expect(sheet.queryByRole('alert')).toBeNull();
    });

    it('drops the late answer of an earlier opening', async () => {
      const { http } = setup({ activity: '100', map, layouts });
      await ready();
      let answer: (value: unknown) => void = () => {};
      http.get.mockImplementationOnce(() => new Promise((done) => (answer = done)) as never);
      const first = await fromWeb();
      await userEvent.click(first.getByRole('button', { name: 'Close' }));
      const sheet = await fromWeb();
      const changes = 'keys will change: Mute, Up, Down, OK';
      expect(await sheet.findByText(/keys? will change:/)).toHaveTextContent(changes);
      // What the first opening asked for, as it was then: no layout, no remote.
      answer({ layouts: {}, slots: [] });
      await new Promise((resolve) => setTimeout(resolve, 20));
      expect(sheet.getByText(/keys? will change:/)).toHaveTextContent(changes);
    });

    it('is not offered in Off, which has no web remote', async () => {
      const { http } = setup({ map, layouts });
      const sheet = await copySheet();
      expect(sheet.queryByRole('option', { name: /Web remote/ })).toBeNull();
      expect(http.get).not.toHaveBeenCalledWith('/api/ui-remote-layout');
    });

    it('is the first choice when no other remote is paired', async () => {
      const slots = rfStatusFixture.slots.slice(0, 1);
      setup({ activity: '100', map, layouts, rfStatus: { ...rfStatusFixture, slots } });
      const sheet = await copySheet();
      expect(sheet.getByLabelText('Copy from')).toHaveDisplayValue('Web remote · Watch TV');
    });
  });

  it('previews a preset before binding its keys in the shown activity only', async () => {
    const { posts } = setup();
    await ready();
    await pickActivity('Watch TV');

    await userEvent.click(
      screen.getByRole('button', { name: 'Navigation and volume from a device' }),
    );
    const sheet = await screen.findByRole('dialog');
    await userEvent.selectOptions(within(sheet).getByLabelText('Device'), 'Amp');
    const preview = within(sheet).getByRole('list', { name: 'Keys the preset binds' });
    expect(
      within(preview)
        .getAllByRole('listitem')
        .map((row) => row.textContent?.trim()),
    ).toEqual(['Volume up → VolumeUp', 'Volume down → VolumeDown', 'Mute → Mute']);
    await userEvent.click(within(sheet).getByRole('button', { name: 'Bind 3 keys' }));

    expect(key('Volume up')).toHaveAccessibleName('Volume up: Amp › VolumeUp (Set here) · Vol +');
    await userEvent.click(save());
    expect(posts[0]?.body).toEqual({
      activities: {
        '-1': { VolumeMute: ampMute },
        '100': {
          VolumeUp: { type: 'command', action: 'device_cmd', deviceId: '2', command: 'VolumeUp' },
          VolumeDown: {
            type: 'command',
            action: 'device_cmd',
            deviceId: '2',
            command: 'VolumeDown',
          },
          VolumeMute: ampMute,
        },
      },
      devices: {},
      layers: {},
    });
  });

  it("keeps a key's fixed value when a preset binds it to the same command", async () => {
    // docs/API.md 12.4: the same device and command keeps it, another command drops it
    const ampUp = { type: 'command', action: 'device_cmd', deviceId: '2', command: 'VolumeUp' };
    const { posts } = setup({
      map: {
        activities: {
          '-1': { VolumeMute: ampMute },
          '100': { VolumeUp: { ...ampUp, value: 30 }, VolumeDown: { ...ampUp, value: 20 } },
        },
      },
    });
    await ready();
    await pickActivity('Watch TV');

    await userEvent.click(
      screen.getByRole('button', { name: 'Navigation and volume from a device' }),
    );
    const sheet = await screen.findByRole('dialog');
    await userEvent.selectOptions(within(sheet).getByLabelText('Device'), 'Amp');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Bind 3 keys' }));
    await userEvent.click(save());
    expect((posts[0]?.body as RemoteSlotMap).activities['100']).toEqual({
      VolumeUp: { ...ampUp, value: 30 },
      VolumeDown: { type: 'command', action: 'device_cmd', deviceId: '2', command: 'VolumeDown' },
      VolumeMute: ampMute,
    });
  });

  it("keeps an activity's navigation keys out of reach in that activity only", async () => {
    setup({
      map: {
        activities: {
          '-1': { VolumeMute: ampMute },
          '100': { navKeys: { select: 'Ha1', up: 'RockerUp' } },
        },
      },
    });
    await ready();

    // Off has no navigation keys: Light 1 is a key like the others.
    expect(key('Light 1')).not.toHaveAttribute('aria-disabled', 'true');
    await pickActivity('Watch TV');
    const light = key('Light 1');
    expect(light).toHaveAttribute('aria-disabled', 'true');
    await userEvent.click(light);
    expect(screen.queryByRole('dialog')).toBeNull();
    expect(screen.getByText(/A navigation key of this activity/)).toBeTruthy();
    expect(screen.getByLabelText('Select', { selector: 'select' })).toHaveDisplayValue('Light 1');
  });

  it('sets a navigation key per activity, a key doing one role at a time', async () => {
    const { posts } = setup({
      map: { activities: { '-1': { VolumeMute: ampMute }, '100': { navKeys: { up: 'Select' } } } },
    });
    await ready();
    await pickActivity('Watch TV');

    await userEvent.selectOptions(screen.getByLabelText('Select', { selector: 'select' }), 'OK');
    await userEvent.selectOptions(screen.getByLabelText('Back', { selector: 'select' }), 'Back');
    await userEvent.click(save());
    await waitFor(() => expect(posts).toHaveLength(1));
    const sent = posts[0]!.body as RemoteSlotMap;
    expect(sent.activities['100']).toEqual({ navKeys: { select: 'Select', back: 'Back' } });
    expect(sent.activities['-1']).toEqual({ VolumeMute: ampMute });
  });

  it('asks for all six navigation keys everywhere while the touchscreen is off', async () => {
    const { posts } = setup({ config: { touchEnabled: false } });
    await ready();

    // The banner's live text comes a frame after it is drawn
    const missing = await screen.findByText(/Missing in: Off, Watch TV/);
    const banner = missing.closest('.banner') as HTMLElement;
    expect(screen.getAllByText('Needed with the touchscreen off')).toHaveLength(6);
    await userEvent.selectOptions(screen.getByLabelText('Up', { selector: 'select' }), 'Volume up');
    expect(save()).toBeDisabled();

    await userEvent.click(within(banner).getByRole('button', { name: 'Use the default keys' }));
    await waitFor(() => expect(screen.queryByText(/Missing in:/)).toBeNull());
    await userEvent.click(save());
    await waitFor(() => expect(posts).toHaveLength(1));
    const sent = posts[0]!.body as RemoteSlotMap;
    // The key chosen stays; the default for Up is not taken twice.
    expect(sent.activities['-1']!['navKeys']).toEqual({
      up: 'VolumeUp',
      down: 'RockerDown',
      left: 'Ha2',
      right: 'Ha4',
      select: 'Ha1',
      back: 'Ha3',
    });
    expect(sent.activities['100']!['navKeys']).toEqual({
      up: 'RockerUp',
      down: 'RockerDown',
      left: 'Ha2',
      right: 'Ha4',
      select: 'Ha1',
      back: 'Ha3',
    });
  });

  it("shows a Companion's keys, numbers included, without device pages or a push", async () => {
    setup({ slot: '2' });
    await ready();

    expect(key('Number 5')).toBeTruthy();
    expect(key('Light 1')).toBeTruthy();
    expect(screen.getByRole('tab', { name: 'Device' })).toBeDisabled();
    expect(screen.queryByRole('button', { name: 'Push to remote' })).toBeNull();
    expect(screen.queryByRole('button', { name: 'Show the screen' })).toBeNull();
    expect(screen.queryByRole('group', { name: 'Keyboard' })).toBeNull();
  });

  it("binds a Smart Keyboard's typing keys under the names the Hub gives them", async () => {
    const slots = rfStatusFixture.slots.map((slot) =>
      slot.slot === 2 ? { ...slot, model: 'smart_keyboard' } : slot,
    );
    const { posts } = setup({ slot: '2', rfStatus: { ...rfStatusFixture, slots } });
    await ready();

    expect(key('Media')).toBeTruthy();
    expect(screen.queryByRole('button', { name: /^Light 1:/ })).toBeNull();
    const typing = screen.getByRole('group', { name: 'Keyboard' });
    await userEvent.click(within(typing).getByRole('button', { name: /^Letter Q:/ }));
    const editor = await screen.findByRole('dialog', { name: /Letter Q/ });
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'command');
    await pickCommand(editor, 'Mute');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(key('Letter Q')).toHaveAccessibleName('Letter Q: TV › Mute (Set here)');

    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({ activities: { '-1': { KeyQ: tvMute } } });
  });

  it("sets the long press of a Companion's Off, whose press ends the activity", async () => {
    const { posts } = setup({ slot: '2' });
    await ready();

    await userEvent.click(key('Off'));
    expect(screen.getByText(/A press always ends the activity/)).toBeTruthy();
    const editor = await screen.findByRole('dialog', { name: /Off/ });
    const action = within(editor).getByLabelText('Action type');
    expect(within(action).getByRole('option', { selected: true })).toHaveTextContent(
      'Ends the activity',
    );
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'help');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(key('Off')).toHaveAccessibleName(
      'Off: Ends the activity · Long press: Activity help (Fixed)',
    );

    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      activities: { '-1': { PowerOffActivity: { longPress: { type: 'help', action: 'help' } } } },
    });
  });

  it('shows a press stored on Off, and ends the activity again without losing what Off inherits', async () => {
    const help = { type: 'help', action: 'help' };
    const stop = { type: 'activity_stop', action: 'activity_stop' };
    const volumeUp = { action: 'device_cmd', deviceId: '2', command: 'VolumeUp' };
    const { posts } = setup({
      slot: '2',
      map: { activities: { '-1': { PowerOffActivity: { ...volumeUp, longPress: help } } } },
    });
    await ready();
    await pickActivity('Watch TV');

    // The Hub runs the stored press instead of ending the activity.
    expect(key('Off')).toHaveAccessibleName(
      'Off: Amp › VolumeUp · Long press: Activity help (Inherited)',
    );
    await userEvent.click(key('Off'));
    expect(screen.queryByText(/A press always ends the activity/)).toBeNull();
    const editor = await screen.findByRole('dialog', { name: /Off/ });
    expect(within(editor).getByRole('tab', { name: 'Short press' })).toHaveAttribute(
      'aria-selected',
      'true',
    );
    // None then stores a stop over the inherited press, under Off's own words.
    const none = within(within(editor).getByLabelText('Action type')).getByRole('option', {
      name: 'Ends the activity',
    });
    expect(none).toHaveValue('none');
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'none');
    await userEvent.click(within(editor).getByRole('tab', { name: 'Double press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'activity_stop');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));

    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      activities: { '100': { PowerOffActivity: { ...stop, longPress: help, doublePress: stop } } },
    });
  });

  it("ends the activity with Off's None over an inherited Off that does nothing", async () => {
    const volumeUp = { action: 'device_cmd', deviceId: '2', command: 'VolumeUp' };
    const { posts } = setup({
      slot: '2',
      map: {
        activities: {
          '-1': { PowerOffActivity: {} },
          '100': { PowerOffActivity: volumeUp },
        },
      },
    });
    await ready();

    // An Off that does nothing, opened and saved untouched, still does nothing.
    await userEvent.click(key('Off'));
    let editor = await screen.findByRole('dialog', { name: /Off/ });
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(key('Off')).toHaveAccessibleName('Off: Unmapped (Set here)');
    expect(save()).toBeDisabled();

    await pickActivity('Watch TV');
    await userEvent.click(key('Off'));
    editor = await screen.findByRole('dialog', { name: /Off/ });
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'none');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(key('Off')).toHaveAccessibleName('Off: Stop activity (Power off) (Set here)');
    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      activities: { '100': { PowerOffActivity: { action: 'activity_stop' } } },
    });
  });

  it('keeps an Off that does nothing doing nothing when only its long press is set', async () => {
    const help = { type: 'help', action: 'help' };
    const { posts } = setup({
      slot: '2',
      map: { activities: { '100': { PowerOffActivity: {} } } },
    });
    await ready();
    await pickActivity('Watch TV');
    expect(key('Off')).toHaveAccessibleName('Off: Unmapped (Set here)');

    await userEvent.click(key('Off'));
    const editor = await screen.findByRole('dialog', { name: /Off/ });
    const action = within(editor).getByLabelText('Action type');
    expect(within(action).getByRole('option', { selected: true })).toHaveTextContent(
      'Unmapped (do nothing)',
    );
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'help');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(key('Off')).toHaveAccessibleName('Off: Long press: Activity help (Set here)');
    expect(screen.getByText('Long press: Activity help')).toBeTruthy();
    expect(screen.queryByText(/the inherited binding is not used/)).toBeNull();
    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      activities: {
        '100': { PowerOffActivity: { type: 'none', action: 'none', longPress: help } },
      },
    });
  });

  it('shows the double press of a key stored as nothing plus a double press', async () => {
    const help = { type: 'help', action: 'help' };
    setup({
      slot: '2',
      map: {
        activities: { '100': { VolumeMute: { type: 'none', action: 'none', doublePress: help } } },
      },
    });
    await ready();
    await pickActivity('Watch TV');
    await userEvent.click(key('Mute'));
    expect(screen.getByText('Double press: Activity help')).toBeTruthy();
    expect(screen.queryByText(/the inherited binding is not used/)).toBeNull();
  });

  it("never turns a key layer's Off press into the end of the activity with None", async () => {
    const help = { type: 'help', action: 'help' };
    const volumeUp = { action: 'device_cmd', deviceId: '2', command: 'VolumeUp' };
    const { posts } = setup({
      slot: '2',
      map: { activities: {}, layers: { kodi: { PowerOffActivity: volumeUp } } },
    });
    await ready();
    await userEvent.click(screen.getByRole('tab', { name: 'Key layer' }));
    await userEvent.click(key('Off'));
    const editor = await screen.findByRole('dialog', { name: /Off/ });
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'none');
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'help');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      layers: { kodi: { PowerOffActivity: { type: 'none', action: 'none', longPress: help } } },
    });
  });

  it("keeps a key layer's Off that does nothing doing nothing when only its long press is set", async () => {
    const help = { type: 'help', action: 'help' };
    const { posts } = setup({
      slot: '2',
      map: { activities: {}, layers: { kodi: { PowerOffActivity: {} } } },
    });
    await ready();
    await userEvent.click(screen.getByRole('tab', { name: 'Key layer' }));
    await userEvent.click(key('Off'));
    const editor = await screen.findByRole('dialog', { name: /Off/ });
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'help');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      layers: { kodi: { PowerOffActivity: { type: 'none', action: 'none', longPress: help } } },
    });
  });

  it("reads Off in a key layer as hub_rf does, and leaves a touch remote's alone", async () => {
    const help = { type: 'help', action: 'help' };
    const sleep = { type: 'sleep_timer', action: 'sleep_timer' };
    const stop = { type: 'activity_stop', action: 'activity_stop' };
    const { posts } = setup({
      slot: '2',
      map: {
        activities: {},
        layers: {
          kodi: { PowerOffActivity: { longPress: help } },
          mpd: { PowerOffActivity: { longPress: help } },
          tv: {},
        },
      },
    });
    await ready();
    await userEvent.click(screen.getByRole('tab', { name: 'Key layer' }));
    expect(key('Off')).toHaveAccessibleName(
      'Off: Ends the activity · Long press: Activity help (Set here)',
    );
    await userEvent.click(key('Off'));
    expect(screen.getByText('Ends the activity · Long press: Activity help')).toBeTruthy();
    expect(screen.getByText(/A press always ends the activity/)).toBeTruthy();
    // Its press ends the activity, and None keeps it so, with the hold or without.
    let editor = await screen.findByRole('dialog', { name: /Off/ });
    const action = within(editor).getByLabelText('Action type');
    expect(within(action).getByRole('option', { selected: true })).toHaveTextContent(
      'Ends the activity',
    );
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'sleep_timer');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    await userEvent.selectOptions(screen.getByLabelText('Key layer'), 'mpd');
    await userEvent.click(key('Off'));
    editor = await screen.findByRole('dialog', { name: /Off/ });
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'none');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));

    // A layer without Off: a hold set alone keeps the press doing nothing, as None says.
    await userEvent.selectOptions(screen.getByLabelText('Key layer'), 'tv');
    await userEvent.click(key('Off'));
    editor = await screen.findByRole('dialog', { name: /Off/ });
    expect(
      within(within(editor).getByLabelText('Action type')).getByRole('option', { selected: true }),
    ).toHaveTextContent('Unmapped (do nothing)');
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'help');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));

    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      layers: {
        kodi: { PowerOffActivity: { ...stop, longPress: sleep } },
        mpd: { PowerOffActivity: stop },
        tv: { PowerOffActivity: { type: 'none', action: 'none', longPress: help } },
      },
    });
  });

  it('renames a key layer, refusing a bad or a taken name, and saves its toggles renamed', async () => {
    const toggle = { action: 'layer_toggle', layer: 'kodi' };
    const { posts } = setup({
      map: { activities: { '100': { Red: toggle } }, layers: { kodi: {}, tv: {}, '100': {} } },
    });
    await ready();
    await userEvent.click(screen.getByRole('tab', { name: 'Key layer' }));
    await userEvent.selectOptions(screen.getByLabelText('Key layer'), 'kodi');

    await userEvent.click(screen.getByRole('button', { name: 'Rename' }));
    const sheet = screen.getByRole('dialog', { name: 'Rename the layer kodi' });
    const name = within(sheet).getByLabelText('Layer name');
    await userEvent.clear(name);
    await userEvent.type(name, 'tv');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Rename' }));
    expect(within(sheet).getByText('A layer of that name already exists.')).toBeInTheDocument();
    await userEvent.clear(name);
    await userEvent.type(name, '42');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Rename' }));
    expect(within(sheet).getByText(/^A layer name is 1 to 23 letters/)).toBeInTheDocument();
    await userEvent.clear(name);
    await userEvent.type(name, 'media');
    await userEvent.click(within(sheet).getByRole('button', { name: 'Rename' }));

    expect(screen.queryByRole('dialog', { name: /Rename the layer/ })).toBeNull();
    expect(screen.getByLabelText('Key layer')).toHaveDisplayValue('media');
    await userEvent.click(save());
    expect(posts[0]).toMatchObject({
      body: {
        activities: { '100': { Red: { action: 'layer_toggle', layer: 'media' } } },
        layers: { media: {}, tv: {}, '100': {} },
      },
    });

    // An activity's own layer keeps the name it has from the activity.
    await userEvent.selectOptions(screen.getByLabelText('Key layer'), '100');
    expect(screen.queryByRole('button', { name: 'Rename' })).toBeNull();
  });

  it('leaves nothing to save after clearing a map that is already empty', async () => {
    setup({ map: { activities: {}, devices: {} } });
    await ready();

    await userEvent.click(screen.getByRole('button', { name: 'Clear the map' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Clear the map' }),
    );
    expect(save()).toBeDisabled();
  });

  it('clears the map in the editor once confirmed, for Save to write', async () => {
    const { posts } = setup();
    await ready();

    await userEvent.click(screen.getByRole('button', { name: 'Clear the map' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Clear the map of slot 1?' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(save()).toBeDisabled();

    await userEvent.click(screen.getByRole('button', { name: 'Clear the map' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Clear the map' }),
    );
    expect(posts).toEqual([]);
    await userEvent.click(save());
    expect(posts).toEqual([
      { path: '/api/rf-mapping-save?slot=1', body: { activities: {}, devices: {}, layers: {} } },
    ]);
  });

  it("opens no editor for Off in a touch remote's key layer", async () => {
    setup({ map: { activities: {}, layers: { kodi: {} } } });
    await ready();
    await userEvent.click(screen.getByRole('tab', { name: 'Key layer' }));
    expect(key('Off')).toHaveAccessibleName('Off: Ends the activity (Fixed)');
    await userEvent.click(key('Off'));
    expect(screen.queryByRole('dialog', { name: /Off/ })).toBeNull();
  });

  it('keeps what a key inherits through an edit of one of its presses', async () => {
    const help = { type: 'help', action: 'help' };
    const { posts } = setup({
      map: {
        activities: {
          '-1': {
            VolumeMute: { ...ampMute, longPress: help },
            Guide: { longPress: help },
            Info: { ...ampMute, confirm: true, longPressMs: 5000 },
          },
        },
      },
    });
    await ready();
    await pickActivity('Watch TV');

    // Only Off's press ends the activity.
    expect(key('Guide')).toHaveAccessibleName('Guide: Long press: Activity help (Inherited)');

    // Opened and saved as it is, a key stays inherited, whatever it stores.
    for (const name of ['Mute', 'Guide', 'Info']) {
      await userEvent.click(key(name));
      const opened = await screen.findByRole('dialog', { name: new RegExp(name) });
      await userEvent.click(within(opened).getByRole('button', { name: 'Save' }));
      expect(save()).toBeDisabled();
    }

    // An edit undone on another tab leaves it inherited too.
    await userEvent.click(key('Mute'));
    const undone = await screen.findByRole('dialog', { name: /Mute/ });
    await userEvent.click(within(undone).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(undone).getByLabelText('Action type'), 'activity_stop');
    await userEvent.click(within(undone).getByRole('tab', { name: 'Double press' }));
    await userEvent.click(within(undone).getByRole('tab', { name: 'Long press' }));
    await userEvent.selectOptions(within(undone).getByLabelText('Action type'), 'help');
    await userEvent.click(within(undone).getByRole('button', { name: 'Save' }));
    expect(save()).toBeDisabled();

    await userEvent.click(key('Mute'));
    const editor = await screen.findByRole('dialog', { name: /Mute/ });

    await userEvent.click(within(editor).getByRole('tab', { name: 'Double press' }));
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'activity_stop');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      activities: {
        '100': {
          VolumeMute: {
            ...ampMute,
            longPress: help,
            doublePress: { type: 'activity_stop', action: 'activity_stop' },
          },
        },
      },
    });
  });

  it("saves a change of a key's timing alone", async () => {
    const help = { type: 'help', action: 'help' };
    const { posts } = setup({
      map: { activities: { '-1': { VolumeMute: { ...ampMute, longPress: help } } } },
    });
    await ready();
    await userEvent.click(key('Mute'));
    const editor = await screen.findByRole('dialog', { name: /Mute/ });
    await userEvent.click(within(editor).getByRole('tab', { name: 'Long press' }));
    const threshold = within(editor).getByRole('spinbutton', { name: 'Long press threshold (ms)' });
    fireEvent.input(threshold, { target: { value: '900' } });
    fireEvent.blur(threshold);
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    await userEvent.click(save());
    expect(posts[0]!.body).toMatchObject({
      activities: { '-1': { VolumeMute: { ...ampMute, longPress: help, longPressMs: 900 } } },
    });
  });

  it('holds Push back while the map has unsaved changes, which the remote would not get', async () => {
    const { router, http } = setup();
    await ready();
    expect(router.pushHeld).toBe(false);
    const stopMute = async () => {
      await userEvent.click(key('Mute'));
      const editor = await screen.findByRole('dialog', { name: /Mute/ });
      await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'activity_stop');
      await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    };

    await stopMute();
    expect(router.pushHeld).toBe(true);
    await userEvent.click(screen.getByRole('button', { name: 'Revert' }));
    expect(router.pushHeld).toBe(false);

    // A save in flight still holds Push: the Hub has not stored the map yet.
    let done = () => {};
    http.post.mockImplementationOnce(
      () => new Promise((resolve) => (done = () => resolve({ ok: true }))),
    );
    await stopMute();
    await userEvent.click(save());
    expect(router.pushHeld).toBe(true);
    done();
    await waitFor(() => expect(router.pushHeld).toBe(false));
  });

  it('offers no copy while a save runs, which the copy would race', async () => {
    const { http } = setup();
    await ready();
    let done = () => {};
    http.post.mockImplementationOnce(
      () => new Promise((resolve) => (done = () => resolve({ ok: true }))),
    );
    await pickActivity('Watch TV');
    await userEvent.click(key('Mute'));
    const editor = await screen.findByRole('dialog', { name: /Mute/ });
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'activity_stop');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));

    await userEvent.click(save());
    expect(screen.getByRole('button', { name: 'Copy from' })).toBeDisabled();
    done();
    await waitFor(() => expect(screen.getByRole('button', { name: 'Copy from' })).toBeEnabled());
  });

  it('copies to a remote without a screen as one', async () => {
    const { posts } = setup({ slot: '2' });
    await ready();
    await userEvent.click(screen.getByRole('button', { name: 'Copy from' }));
    const sheet = await screen.findByRole('dialog', { name: 'Copy to slot 2' });
    await userEvent.click(within(sheet).getByRole('button', { name: 'Copy' }));
    expect(posts[0]).toMatchObject({ body: { targetHasScreen: false } });
  });

  it('binds the gestures of a running activity on a remote that has the gesture screen', async () => {
    const rfStatus = structuredClone(rfStatusFixture) as RfStatusEvent;
    rfStatus.slots[0]!.gestures = true;
    const { posts } = setup({ rfStatus, map: { activities: { '-1': {}, '100': {} } } });
    await ready();
    // Not in Off / idle, where a binding would act unseen in every activity.
    expect(screen.queryByRole('group', { name: 'Gestures' })).toBeNull();

    await pickActivity('Watch TV');
    const pad = within(screen.getByRole('group', { name: 'Gestures' }));
    for (const name of ['Swipe up', 'Swipe down', 'Swipe left', 'Swipe right', 'Tap']) {
      expect(pad.getByRole('button', { name: new RegExp(`^${name}:`) })).toBeInTheDocument();
    }
    expect(screen.queryByText(/has no gesture screen yet/)).toBeNull();

    await userEvent.click(pad.getByRole('button', { name: /^Swipe up:/ }));
    const editor = await screen.findByRole('dialog', { name: /Swipe up/ });
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'Device command');
    await pickCommand(editor, 'Mute', { device: 'TV' });
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    await userEvent.click(save());

    const [{ body }] = posts as unknown as [{ body: RemoteSlotMap }];
    expect(body.activities['100']?.['SwipeUp']).toMatchObject({ command: 'Mute' });
    expect(body.activities['-1']).not.toHaveProperty('SwipeUp');
  });

  it('shows the number pad and the gesture note of a running activity on a touch remote', async () => {
    setup();
    await ready();
    expect(screen.queryByRole('group', { name: 'Number pad' })).toBeNull();

    await pickActivity('Watch TV');
    expect(screen.getByRole('group', { name: 'Number pad' })).toBeTruthy();
    // The Ultimate in slot 1 reports no gesture screen.
    expect(screen.getByText(/has no gesture screen yet/)).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Number keys from a device' })).toBeInTheDocument();
  });

  it('opens a running activity on its number pad or its favourites', async () => {
    const { posts } = setup({ map: { activities: { '-1': {}, '100': {} } } });
    await ready();
    await pickActivity('Watch TV');
    const opens = screen.getByRole('combobox', { name: 'Opens on' });
    expect(opens).toHaveValue('commands');
    await userEvent.selectOptions(opens, 'numpad');
    expect(opens).toHaveValue('numpad');
    await userEvent.selectOptions(opens, 'favorites');
    await userEvent.click(save());
    expect(posts[0]).toMatchObject({ body: { activities: { '100': { startPage: 'favorites' } } } });
  });

  it('reads the numpadFirst of a map saved before startPage, and replaces it', async () => {
    const { posts } = setup({ map: { activities: { '-1': {}, '100': { numpadFirst: true } } } });
    await ready();
    await pickActivity('Watch TV');
    const opens = screen.getByRole('combobox', { name: 'Opens on' });
    expect(opens).toHaveValue('numpad');
    await userEvent.selectOptions(opens, 'commands');
    await userEvent.click(save());
    const [{ body }] = posts as unknown as [{ body: RemoteSlotMap }];
    expect(body.activities['100']?.['numpadFirst']).toBeUndefined();
    expect(body.activities['100']?.['startPage']).toBeUndefined();
  });

  it('edits a running activity’s favourites, with their long press, and saves them', async () => {
    const fav = { label: 'Mute', deviceId: '2', command: 'Mute' };
    const { posts } = setup({
      map: { activities: { '-1': {}, '100': { favoritesEnabled: true, favorites: [fav] } } },
    });
    await ready();
    // Off has no favourites: the grid is a page of a running activity's screen.
    expect(screen.queryByRole('list', { name: 'Favourites' })).toBeNull();

    await pickActivity('Watch TV');
    const list = within(screen.getByRole('list', { name: 'Favourites' }));
    expect(screen.getByRole('switch', { name: 'Show the favourites grid' })).toBeChecked();
    await userEvent.click(list.getByRole('button', { name: 'More for Mute' }));
    await userEvent.click(screen.getByRole('menuitem', { name: 'Long and double press' }));
    const editor = await screen.findByRole('dialog', { name: /Mute/ });
    expect(within(editor).getAllByText(/Long press/).length).toBeGreaterThan(0);
    await userEvent.click(within(editor).getByRole('button', { name: 'Close' }));

    await userEvent.click(screen.getByRole('switch', { name: /^Icons only/ }));
    await userEvent.click(save());
    expect(posts[0]).toMatchObject({
      body: {
        activities: {
          '100': { favoritesEnabled: true, favoritesIconOnly: true, favorites: [fav] },
        },
      },
    });
  });

  it('loads the screen renderer only when the preview is opened', async () => {
    const { loadRenderer } = setup({
      config: { theme: 'colourful', layout: 'list', font_size: 1, language_id: 1 },
    });
    const preview: RemotePreviewModule = {
      loadHubRenderer: vi.fn(),
      writeRemoteConfig: vi.fn(),
      loadTheme: vi.fn(async () => true),
      remoteActivityId: (id) => id,
      render: vi.fn(),
    };
    loadRenderer.mockResolvedValue({ preview, module: 'wasm' });
    HTMLCanvasElement.prototype.getContext = vi.fn();
    await ready();
    expect(loadRenderer).not.toHaveBeenCalled();

    await userEvent.click(screen.getByRole('button', { name: 'Show the screen' }));
    expect(loadRenderer).toHaveBeenCalledWith('http://hub.test');
    await waitFor(() =>
      expect(preview.render).toHaveBeenLastCalledWith(
        'wasm',
        expect.any(HTMLCanvasElement),
        expect.objectContaining({
          view: 'activities',
          active: '',
          theme: 'colourful',
          layout: 'list',
          fontSize: 'large',
          language: 'de',
        }),
      ),
    );
    // The screen follows the edited activity, until a view is picked in the bar.
    await pickActivity('Watch TV');
    await waitFor(() =>
      expect(preview.render).toHaveBeenLastCalledWith(
        'wasm',
        expect.anything(),
        expect.objectContaining({
          view: 'commands',
          active: '100',
          fontSize: 'large',
          language: 'de',
        }),
      ),
    );
    await userEvent.click(screen.getByRole('tab', { name: 'Devices' }));
    expect(preview.render).toHaveBeenLastCalledWith(
      'wasm',
      expect.anything(),
      expect.objectContaining({ view: 'devices' }),
    );
  });

  it('says when no remote is paired, and still sets up the slot', async () => {
    const slots = rfStatusFixture.slots.map((slot) => ({ ...slot, active: false }));
    setup({ rfStatus: { ...rfStatusFixture, slots } });
    await ready();
    expect(await screen.findByText(/No remote is paired with the Hub/)).toBeTruthy();
  });

  it('offers no save after a failed read, which would wipe the map', async () => {
    setup({ map: new Error('timeout') });
    expect(await screen.findByText("The slot's key map could not be read: timeout")).toBeTruthy();
    expect(screen.queryByRole('button', { name: 'Save to the Hub' })).toBeNull();
  });

  it('creates a key layer and refuses a name the Hub does not take', async () => {
    const { posts } = setup();
    await ready();
    await userEvent.click(screen.getByRole('tab', { name: 'Key layer' }));
    const name = screen.getByLabelText('New layer');

    await userEvent.type(name, '42');
    await userEvent.click(screen.getByRole('button', { name: 'Create' }));
    expect(await screen.findByText(/A layer name is 1 to 23 letters/)).toBeTruthy();

    await userEvent.clear(name);
    await userEvent.type(name, 'kodi');
    await userEvent.click(screen.getByRole('button', { name: 'Create' }));
    await userEvent.click(save());
    expect(posts[0]?.body).toMatchObject({ layers: { kodi: {} } });
  });

  it('pushes to the remote only what the Hub stored', async () => {
    const { posts } = setup();
    await ready();
    const push = screen.getByRole('button', { name: 'Push to remote' });

    await userEvent.click(key('Mute'));
    const editor = await screen.findByRole('dialog');
    await userEvent.selectOptions(within(editor).getByLabelText('Action type'), 'none');
    await userEvent.click(within(editor).getByRole('button', { name: 'Save' }));
    expect(push).toBeDisabled();

    await userEvent.click(screen.getByRole('button', { name: 'Revert' }));
    await userEvent.click(push);
    expect(posts.map((post) => post.path)).toEqual(['/api/rf/push-config']);
  });

  it("moves a device in this remote's own device list, saves it, and goes back to the Hub's order", async () => {
    const { posts, hubMap } = setup({ map: { activities: {}, devices: {}, layers: {} } });
    await ready();
    await userEvent.click(screen.getByRole('tab', { name: 'Device' }));
    const list = () => within(screen.getByRole('list', { name: 'Device list on this remote' }));
    const order = () =>
      list()
        .getAllByRole('listitem')
        .map((row) => row.textContent?.trim());
    expect(order()).toEqual(['TV', 'Amp', 'Projector']);
    // The Hub's order: nothing to go back to yet.
    expect(screen.queryByRole('button', { name: "Use the Devices tab's order" })).toBeNull();

    await userEvent.click(list().getByRole('button', { name: 'More for Projector' }));
    expect(screen.getByRole('menuitem', { name: 'Move down' })).toBeDisabled();
    await userEvent.click(screen.getByRole('menuitem', { name: 'Move up' }));
    expect(order()).toEqual(['TV', 'Projector', 'Amp']);

    hubMap.current = { activities: {}, devices: {}, layers: {}, deviceOrder: ['1', '3', '2'] };
    await userEvent.click(save());
    expect(posts[0]).toEqual({
      path: '/api/rf-mapping-save?slot=1',
      body: { activities: {}, devices: {}, layers: {}, deviceOrder: ['1', '3', '2'] },
    });
    await waitFor(() => expect(save()).toBeDisabled());

    await userEvent.click(screen.getByRole('button', { name: "Use the Devices tab's order" }));
    expect(order()).toEqual(['TV', 'Amp', 'Projector']);
    await userEvent.click(save());
    expect(posts[1]!.body).toEqual({ activities: {}, devices: {}, layers: {} });
  });

  it("orders a running activity's devices on its card, keeping its bindings and power order", async () => {
    activities.push({
      id: '101',
      name: 'Movie',
      deviceIds: ['1', '2', '3'],
      startSequence: [],
      stopSequence: [],
    });
    try {
      const { posts } = setup({
        map: { activities: { '101': { VolumeMute: ampMute } }, devices: {}, layers: {} },
      });
      await ready();
      // Off has no card.
      expect(screen.queryByRole('list', { name: 'Devices on the activity card' })).toBeNull();
      await pickActivity('Movie');
      const list = within(screen.getByRole('list', { name: 'Devices on the activity card' }));
      const order = () => list.getAllByRole('listitem').map((row) => row.textContent?.trim());
      expect(order()).toEqual(['TV', 'Amp', 'Projector']);

      await userEvent.click(list.getByRole('button', { name: 'More for TV' }));
      expect(screen.getByRole('menuitem', { name: 'Move up' })).toBeDisabled();
      await userEvent.click(screen.getByRole('menuitem', { name: 'Move down' }));
      expect(order()).toEqual(['Amp', 'TV', 'Projector']);
      await userEvent.click(save());
      expect(posts[0]!.body).toEqual({
        activities: { '101': { VolumeMute: ampMute, deviceOrder: ['2', '1', '3'] } },
        devices: {},
        layers: {},
      });
    } finally {
      activities.pop();
    }
  });

  it("draws the preview with this remote's device order and the activity's card order", async () => {
    activities.push({
      id: '101',
      name: 'Movie',
      deviceIds: ['1', '2', '3'],
      startSequence: [],
      stopSequence: [],
    });
    onTestFinished(() => void activities.pop());
    const { loadRenderer } = setup({
      map: {
        deviceOrder: ['3', '1'],
        activities: { '101': { deviceOrder: ['9', '3', '1'] } },
        devices: {},
        layers: {},
      },
    });
    const preview: RemotePreviewModule = {
      loadHubRenderer: vi.fn(),
      writeRemoteConfig: vi.fn(),
      loadTheme: vi.fn(async () => true),
      remoteActivityId: (id) => id,
      render: vi.fn(),
    };
    loadRenderer.mockResolvedValue({ preview, module: 'wasm' });
    HTMLCanvasElement.prototype.getContext = vi.fn();
    await ready();

    await userEvent.click(screen.getByRole('button', { name: 'Show the screen' }));
    await waitFor(() => expect(preview.writeRemoteConfig).toHaveBeenCalled());
    const [, written] = vi.mocked(preview.writeRemoteConfig).mock.lastCall!;
    expect(written.devices.map((d) => d.id)).toEqual(['3', '1', '2']);
    // An id the activity does not use is skipped; the rest keep deviceIds' order.
    expect(written.activities.map((a) => a.deviceIds)).toEqual([['1'], ['3', '1', '2']]);
  });
});
