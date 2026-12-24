import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { flushSync } from 'svelte';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
import { setLocale } from '../../../lib/i18n/index.svelte';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import { HubError } from '../../../lib/services/http';
import type { HubHttpClient } from '../../../lib/services/http';
import type { Device, RfRemoteConfig, RfStatusEvent } from '../../../lib/services/types';
import { remoteConfigFixture } from '../../../test/fixtures/rfRemoteConfig';
import { rfStatusFixture } from '../../../test/fixtures/rfStatus';
import RemoteButtonsScreen from './RemoteButtonsScreen.svelte';

function setup({
  slot = '1',
  answers = [remoteConfigFixture] as (RfRemoteConfig | Error)[],
  refuse = null as HubError | null,
  rfStatus = rfStatusFixture as RfStatusEvent | null,
  hub = { rfStatus } as { rfStatus: RfStatusEvent | null },
  devices = [] as Device[],
} = {}) {
  const posts: { path: string; body: unknown }[] = [];
  const http = {
    baseUrl: 'http://hub.test',
    get: vi.fn<(path: string) => Promise<unknown>>(async (path) => {
      if (path === '/api/rf/status') return rfStatusFixture;
      if (path === '/api/activities') return { activities: [] };
      if (path === '/api/ha-bridge/icons') return { ok: true, icons: {} };
      if (path.startsWith('/api/rf-mapping')) return { activities: { '-1': { Guide: {} } } };
      const next = answers.length > 1 ? answers.shift()! : answers[0]!;
      if (next instanceof Error) throw next;
      return next;
    }),
    post: vi.fn(async (path: string, body: unknown) => {
      if (refuse) throw refuse;
      posts.push({ path, body });
      return { status: 'saved_and_pushed', ok: true };
    }),
  };
  const snackbar = { show: vi.fn() };
  const router = createRouter();
  // The shell gives the page new params on the same route: a test may change them.
  const params = $state({ slot });
  render(RemoteButtonsScreen, {
    props: {
      params,
      http: http as unknown as HubHttpClient,
      // The test's own object, whose RF status it may push again.
      hub: {
        get rfStatus() {
          return hub.rfStatus;
        },
        configChanged: null,
        staleFiles: [],
        markFresh: vi.fn(),
      },
      inventory: { devices, follow: () => undefined },
      snackbar,
      expanded: { current: true },
    },
    context: routerContext(router),
  });
  return { http, posts, snackbar, router, params };
}

const configReads = (http: ReturnType<typeof setup>['http']) =>
  http.get.mock.calls.flatMap(([path]) => (path.startsWith('/api/rf/remote-config') ? path : []));
const form = () => within(screen.getByRole('region', { name: 'Remote settings' }));
const ready = () => screen.findByRole('button', { name: /^Language/ });
const save = () => screen.getByRole('button', { name: 'Save to the Hub' });
const row = (name: string | RegExp) => form().getByRole('button', { name });

async function choose(rowName: RegExp, option: string): Promise<void> {
  await userEvent.click(row(rowName));
  const sheet = await screen.findByRole('dialog');
  await userEvent.click(within(sheet).getByRole('radio', { name: option }));
}

describe('RemoteSettings, on the remotes’ page', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('shows what the Hub stores for the remote, with Save off until a change', async () => {
    setup();

    expect(await ready()).toBeTruthy();
    expect(row(/Language/)).toHaveTextContent('Français');
    expect(row(/Screen timeout/)).toHaveTextContent('15 s');
    expect(row(/Button backlight/)).toHaveTextContent('On while the remote is awake');
    expect(row(/Night starts/)).toHaveTextContent('16:00');
    expect(row(/Theme/)).toHaveTextContent('Colourful');
    expect(row(/Home layout/)).toHaveTextContent('Grid');
    expect(form().getByRole('switch', { name: /Touchscreen/ })).toHaveAttribute(
      'aria-checked',
      'true',
    );
    expect(form().getByRole('spinbutton', { name: 'Brightness' })).toHaveValue(3);
    expect(save()).toBeDisabled();
  });

  it('has the Home Assistant icons, which leave the Save bar alone, once the Hub has such devices', async () => {
    const { posts } = setup({
      devices: [{ id: '11', name: 'Lamp', type: 'HomeAssistant', group: 'light', commands: [] }],
    });
    await ready();
    expect(await form().findByText('Home Assistant icons (all remotes)')).toBeTruthy();
    expect(row(/^Lights/)).toHaveTextContent('Standard icon');
    expect(save()).toBeDisabled();
    expect(posts).toEqual([]);
  });

  it('shows when the remote controls the theme and allows an explicit choice', async () => {
    const config = { ...remoteConfigFixture };
    delete config.theme;
    const { posts } = setup({ answers: [config] });
    await ready();
    expect(row(/Theme/)).toHaveTextContent('Set on remote');
    expect(save()).toBeDisabled();

    // Dark and Light are catalog packages: the choice says so
    await userEvent.click(row(/Theme/));
    const sheet = await screen.findByRole('dialog');
    expect(within(sheet).getByRole('radio', { name: 'Dark' })).toHaveAccessibleDescription(
      /install it on the remote under “Themes and apps”/,
    );
    expect(within(sheet).getByRole('radio', { name: 'Classic' })).not.toHaveAccessibleDescription(
      /Themes and apps/,
    );
    await userEvent.click(within(sheet).getByRole('radio', { name: 'Classic' }));
    expect(row(/Theme/)).toHaveTextContent('Classic');
    await userEvent.click(save());
    expect(posts[0]?.body).toMatchObject({ theme: 'classic' });
  });

  it('keeps the app snackbar above its Save bar', async () => {
    vi.spyOn(HTMLElement.prototype, 'offsetHeight', 'get').mockReturnValue(72);
    setup();
    await ready();
    vi.restoreAllMocks();

    expect(appSnackbar().clearance).toBe(72);
  });

  it('saves the changed settings with the rest of the file, then shows what the Hub stored', async () => {
    const stored = { ...remoteConfigFixture, language: 'de', touchEnabled: false };
    const { posts, http, snackbar } = setup({ answers: [remoteConfigFixture, stored] });
    await ready();

    await choose(/Language/, 'Deutsch');
    await userEvent.click(form().getByRole('switch', { name: /Touchscreen/ }));
    expect(save()).toBeEnabled();
    await userEvent.click(save());

    expect(posts).toEqual([
      {
        path: '/api/rf/remote-config?slot=1',
        body: expect.objectContaining({
          ...remoteConfigFixture,
          slot: 1,
          language: 'de',
          language_id: 1,
          touchEnabled: false,
          touch: 0,
        }),
      },
    ]);
    await waitFor(() => expect(configReads(http)).toHaveLength(2));
    expect(snackbar.show).toHaveBeenCalledWith(
      'Saved. A remote that is asleep gets the settings when it wakes.',
    );
    expect(row(/Language/)).toHaveTextContent('Deutsch');
    expect(save()).toBeDisabled();
  });

  it('sends each setting changed on the page under all its names', async () => {
    const { posts } = setup();
    await ready();

    await choose(/Language/, 'עברית');
    await choose(/Night ends/, '06:00');
    await choose(/Text size/, 'Extra large');
    await choose(/Touch sensitivity/, 'High');
    for (const name of [
      /Confirm activity switch/,
      /Number pad/,
      /Touch buttons/,
      /Wake on motion/,
      /Power debug log/,
    ]) {
      await userEvent.click(form().getByRole('switch', { name }));
    }
    expect(row(/Language/)).toHaveTextContent('עברית');
    expect(row(/Night ends/)).toHaveTextContent('06:00');
    expect(row(/Text size/)).toHaveTextContent('Extra large');
    await userEvent.click(save());

    expect(posts[0]?.body).toEqual({
      ...remoteConfigFixture,
      slot: 1,
      language: 'he',
      language_id: 6,
      confirmActivity: false,
      confirm_act: 0,
      numpadEnabled: false,
      nightEnd: 6,
      night_end: 6,
      fontSize: 'xlarge',
      font_size: 2,
      capButtonsEnabled: false,
      cap_buttons: 0,
      touchSensitivity: 3,
      touch_sensitivity: 3,
      gyroEnabled: false,
      gyro: 0,
      debugLogging: true,
      debug_logging: 1,
      powerDebug: true,
      power_debug: 1,
      // The settings left alone go back as they were read, under every name too.
      no_screen: 0,
      btn_backlight: 1,
      night_start: 16,
      touch: 1,
      key_ack_enabled: 1,
    });
  });

  it('saves the key ACK and the long and double press timings, within the Hub bounds', async () => {
    const { posts } = setup();
    await ready();

    await userEvent.click(form().getByRole('switch', { name: /Key delivery ACK/ }));
    await userEvent.click(screen.getByRole('button', { name: 'Longer long press' }));
    await userEvent.click(screen.getByRole('button', { name: 'Shorter double press window' }));
    await userEvent.click(save());

    expect(posts[0]?.body).toMatchObject({
      keyAckEnabled: false,
      key_ack_enabled: 0,
      longPressMs: 650,
      doublePressMs: 290,
    });
  });

  it('keeps the changes made here while the Hub pushes its RF state (UI_INVENTORY 19.04)', async () => {
    const hub = $state({ rfStatus: rfStatusFixture as RfStatusEvent | null });
    const { posts } = setup({ hub });
    await ready();
    await userEvent.click(form().getByRole('switch', { name: /Key delivery ACK/ }));
    const longer = screen.getByRole('button', { name: 'Longer long press' });
    await userEvent.click(longer);

    hub.rfStatus = structuredClone(rfStatusFixture);
    hub.rfStatus = structuredClone(rfStatusFixture);
    flushSync();

    expect(longer).toHaveFocus();
    expect(form().getByRole('switch', { name: /Key delivery ACK/ })).not.toBeChecked();
    await userEvent.click(save());
    expect(posts[0]?.body).toMatchObject({ keyAckEnabled: false, longPressMs: 650 });
  });

  it('keeps the saved settings when reading them back fails', async () => {
    const { snackbar } = setup({
      answers: [remoteConfigFixture, new Error('Cannot reach the Hub')],
    });
    await ready();

    await choose(/Language/, 'Deutsch');
    await userEvent.click(save());

    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith(
        'Saved. A remote that is asleep gets the settings when it wakes.',
      ),
    );
    expect(screen.queryByText('The settings of this remote could not be read.')).toBeNull();
    expect(row(/Language/)).toHaveTextContent('Deutsch');
    // Nothing left unsaved: leaving does not ask.
    expect(save()).toBeDisabled();
  });

  it('reads the settings of the next slot when only the slot changes', async () => {
    const [ultimate] = rfStatusFixture.slots;
    const elite = { ...ultimate!, slot: 3, model_name: 'Harmony Elite' };
    const { params, http } = setup({
      rfStatus: { ...rfStatusFixture, slots: [...rfStatusFixture.slots, elite] } as RfStatusEvent,
      answers: [remoteConfigFixture, { ...remoteConfigFixture, slot: 3, language: 'it' }],
    });
    await ready();
    await userEvent.click(form().getByRole('switch', { name: /Headless/ }));
    expect(await screen.findByRole('alertdialog', { name: 'Turn the screen off?' })).toBeTruthy();

    params.slot = '3';
    await waitFor(() => expect(configReads(http).at(-1)).toBe('/api/rf/remote-config?slot=3'));
    await ready();
    expect(row(/Language/)).toHaveTextContent('Italiano');
    expect(screen.queryByRole('alertdialog')).toBeNull();
  });

  it('turns headless mode on only after two confirmations', async () => {
    setup();
    await ready();
    const headless = () => form().getByRole('switch', { name: /Headless/ });

    await userEvent.click(headless());
    let dialog = await screen.findByRole('alertdialog', { name: 'Turn the screen off?' });
    expect(headless()).toHaveAttribute('aria-checked', 'false');
    await userEvent.click(within(dialog).getByRole('button', { name: 'Continue' }));
    dialog = await screen.findByRole('alertdialog', { name: 'The screen stays black' });
    await userEvent.click(within(dialog).getByRole('button', { name: 'Cancel' }));
    expect(headless()).toHaveAttribute('aria-checked', 'false');
    expect(save()).toBeDisabled();

    await userEvent.click(headless());
    await userEvent.click(await screen.findByRole('button', { name: 'Continue' }));
    await userEvent.click(await screen.findByRole('button', { name: 'Turn the screen off' }));
    expect(headless()).toHaveAttribute('aria-checked', 'true');
    expect(save()).toBeEnabled();
  });

  it('keeps the home layout a list while the button map has navigation keys', async () => {
    setup({ answers: [{ ...remoteConfigFixture, navKeysActive: true }] });
    await ready();

    expect(row(/Home layout/)).toHaveTextContent('List');
    expect(row(/Home layout/)).toHaveTextContent('A list while the button map has navigation keys');
    expect(row(/Home layout/)).toBeDisabled();
    // The switch is gone: the keys are set per activity in the button map.
    expect(form().queryByRole('switch', { name: /Physical button navigation/ })).toBeNull();
  });

  it('shows the chosen layout without navigation keys', async () => {
    setup();
    await ready();

    expect(row(/Home layout/)).toHaveTextContent('Grid');
    expect(row(/Home layout/)).toBeEnabled();
  });

  it('asks before leaving with unsaved changes', async () => {
    const { router } = setup();
    await ready();

    await userEvent.click(form().getByRole('switch', { name: /Wake on motion/ }));
    // The remote gets these settings: Push waits for them in the RF banner.
    expect(router.pushHeld).toBe(true);
    await router.navigate('/settings/remotes');
    expect(router.leavePending).toBe(true);
  });

  it('keeps the form off while it saves, and leaving waits for the save', async () => {
    const { http, router } = setup();
    await ready();
    let stored: (reply: { status: string; ok: boolean }) => void = () => {};
    http.post.mockImplementationOnce(() => new Promise((resolve) => (stored = resolve)));

    await userEvent.click(screen.getByRole('button', { name: 'Brighter' }));
    await userEvent.click(save());
    expect(screen.getByRole('button', { name: 'Brighter' })).toBeDisabled();
    expect(form().getByRole('switch', { name: /Number pad/ })).toBeDisabled();
    // The Hub has not stored the settings yet: Push still waits for them.
    expect(router.pushHeld).toBe(true);
    await router.navigate('/settings/remotes');
    expect(router.leavePending).toBe(false);
    expect(router.path).toBe('/');

    stored({ status: 'saved_and_pushed', ok: true });
    await waitFor(() => expect(router.path).toBe('/settings/remotes'));
    expect(router.leavePending).toBe(false);
  });

  it('keeps the input and shows the Hub refusing a save', async () => {
    const refuse = new HubError('http', 'RF OTA in progress', { status: 409 });
    const { snackbar } = setup({ refuse });
    await ready();

    await choose(/Theme/, 'Dark');
    await userEvent.click(save());
    await waitFor(() =>
      expect(snackbar.show).toHaveBeenCalledWith(
        'The settings were not saved: RF OTA in progress',
        { duration: 8000 },
      ),
    );
    expect(row(/Theme/)).toHaveTextContent('Dark');
    expect(save()).toBeEnabled();
  });

  it.each([
    ['a remote without a screen', '2', rfStatusFixture],
    ['an empty slot', '3', rfStatusFixture],
    [
      'a USB dongle, which the Hub serves a settings file for',
      '3',
      {
        ...rfStatusFixture,
        slots: [
          ...rfStatusFixture.slots,
          { ...rfStatusFixture.slots[0]!, slot: 3, model: 'usb_dongle', has_screen: false },
        ],
      },
    ],
  ])('shows the keys only for %s', async (_, slot, rfStatus) => {
    setup({ slot, rfStatus: rfStatus as RfStatusEvent });

    expect(await screen.findByRole('group', { name: 'Remote keys' })).toBeTruthy();
    expect(screen.queryByRole('region', { name: 'Remote settings' })).toBeNull();
  });

  it('reads the status itself when it opens before the Hub pushed one', async () => {
    setup({ rfStatus: null });

    await ready();
    expect(screen.getByRole('tab', { name: 'Ultimate' })).toHaveAttribute('aria-selected', 'true');
  });

  it('takes the form away while the RF service is stopped, and reads it once it runs', async () => {
    const stopped = { ...rfStatusFixture, running: false } as RfStatusEvent;
    const hub = $state({ rfStatus: stopped });
    setup({ hub, answers: [new Error('stopped'), remoteConfigFixture] });
    const message = 'The RF service is not running: remotes come back once it has started.';
    expect(await screen.findByText(message)).toBeTruthy();
    expect(screen.queryByRole('button', { name: /^Language/ })).toBeNull();

    hub.rfStatus = rfStatusFixture as RfStatusEvent;
    await ready();
    hub.rfStatus = stopped;
    expect(await screen.findByText(message)).toBeTruthy();
  });

  it('holds the settings back while a remote receives its update, and says why', async () => {
    const ota = { ...rfStatusFixture.ota, in_progress: true, slot: 1 };
    setup({ rfStatus: { ...rfStatusFixture, ota } as RfStatusEvent });
    await ready();

    await userEvent.click(screen.getByRole('button', { name: 'Brighter' }));
    expect(save()).toBeDisabled();
    expect(screen.getByText(/slot 1/i, { selector: '.problem' })).toBeTruthy();
  });

  it('offers Retry when the settings cannot be read', async () => {
    setup({ answers: [new Error('Cannot reach the Hub'), remoteConfigFixture] });

    await userEvent.click(await screen.findByRole('button', { name: 'Retry' }));
    expect(await ready()).toBeTruthy();
  });
});
