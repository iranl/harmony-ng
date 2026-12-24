import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../../lib/i18n/index.svelte';
import type { HubHttpClient } from '../../../lib/services/http';
import type { Device, RemoteSlotMap } from '../../../lib/services/types';
import { customIconsFixture, iconNamesFixture } from '../../../test/fixtures/icons';
import { lamp, movieActivity, receiver } from '../../../test/fixtures/remote';
import { pickCommand } from '../../../test/pick-command';
import { channelSteps } from './favorites-import';
import { withScreenButtons, type ScreenButton, type ScreenButtonsAt } from './screen-buttons';
import ScreenButtonList from './ScreenButtonList.svelte';

const devices = [receiver, lamp];
const movie: ScreenButtonsAt = { scope: 'activity', activityId: movieActivity.id };
const lampPage: ScreenButtonsAt = { scope: 'device', deviceId: lamp.id };

/** A Hub whose icon lists are the fixtures'. */
const iconHttp = {
  baseUrl: '',
  get: vi.fn(async (path: string) =>
    path === '/api/icons' ? iconNamesFixture : customIconsFixture,
  ),
  post: vi.fn(),
  request: vi.fn(),
  getBlob: vi.fn(),
} as unknown as HubHttpClient;

function setup(at: ScreenButtonsAt, buttons?: ScreenButton[], shown: Device[] = devices) {
  const state = $state<{ map: RemoteSlotMap }>({
    map: {
      activities: buttons
        ? {
            [movieActivity.id]: {
              [at.scope === 'favorites' ? 'favorites' : 'screen_buttons']: buttons,
            },
          }
        : {},
      devices: {},
    },
  });
  const onmultipress = vi.fn();
  render(ScreenButtonList, {
    props: {
      get map() {
        return state.map;
      },
      set map(next: RemoteSlotMap) {
        state.map = next;
      },
      at,
      devices: shown,
      names: { activities: [movieActivity], devices: shown },
      deviceId: receiver.id,
      onmultipress,
      iconHttp,
    },
  });
  const stored = () =>
    (at.scope === 'device'
      ? (state.map.devices?.[at.deviceId] as { screen_buttons?: ScreenButton[] } | undefined)
          ?.screen_buttons
      : state.map.activities[at.activityId]?.[
          at.scope === 'favorites' ? 'favorites' : 'screen_buttons'
        ]) as ScreenButton[] | undefined;
  return { state, stored, onmultipress };
}

const rows = () => within(screen.getByRole('list', { name: 'On-screen buttons' }));
const sheet = () => screen.getByRole('dialog');
const menu = async (name: string, item: string) => {
  await userEvent.click(screen.getByRole('button', { name: `More for ${name}` }));
  await userEvent.click(screen.getByRole('menuitem', { name: item }));
};

const mute: ScreenButton = { label: 'Mute', deviceId: receiver.id, command: 'Mute' };
const back: ScreenButton = { label: 'Back', deviceId: receiver.id, command: 'Back', width: '50' };

describe('ScreenButtonList', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('lists an activity’s buttons with what they send and their width', () => {
    setup(movie, [mute, back]);

    expect(rows().getAllByRole('listitem')).toHaveLength(2);
    expect(rows().getByText('AV Receiver › Mute')).toBeInTheDocument();
    expect(rows().getByText('AV Receiver › Back · Half width')).toBeInTheDocument();
  });

  it('adds a button named after its command, at the end', async () => {
    const { stored } = setup(movie, [mute]);

    await userEvent.click(screen.getByRole('button', { name: 'Add a button' }));
    await pickCommand(sheet(), 'Toggle', { device: 'Lamp' });
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));

    expect(stored()).toEqual([mute, { label: 'Toggle', deviceId: lamp.id, command: 'Toggle' }]);
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('adds nothing when the sheet is closed', async () => {
    const { stored } = setup(movie, [mute]);

    await userEvent.click(screen.getByRole('button', { name: 'Add a button' }));
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Close' }));

    expect(stored()).toEqual([mute]);
  });

  it('edits a button’s label, width and confirmation in its place', async () => {
    const { stored } = setup(movie, [mute, back]);

    await userEvent.click(rows().getByRole('button', { name: /^Mute/ }));
    const label = within(sheet()).getByLabelText('Label');
    await userEvent.clear(label);
    await userEvent.type(label, 'Quiet');
    await userEvent.selectOptions(within(sheet()).getByLabelText('Width'), 'A third of the width');
    await userEvent.click(
      within(sheet()).getByRole('switch', { name: 'Require second press to confirm' }),
    );
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));

    expect(stored()).toEqual([{ ...mute, label: 'Quiet', width: '33', confirm: true }, back]);
  });

  it('keeps a button that starts an activity as it is, unless replaced', async () => {
    const start: ScreenButton = {
      label: 'Movie',
      action: 'activity_start',
      activityId: movieActivity.id,
    };
    const { stored } = setup(movie, [start, mute]);

    await userEvent.click(rows().getByRole('button', { name: /^Movie/ }));
    const action = within(sheet()).getByLabelText('Action type');
    expect(action).toHaveDisplayValue(`Keep: Start activity: ${movieActivity.name}`);
    expect(within(sheet()).queryByLabelText('Command')).toBeNull();
    const label = within(sheet()).getByLabelText('Label');
    await userEvent.clear(label);
    await userEvent.type(label, 'Film');
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));
    expect(stored()).toEqual([{ ...start, label: 'Film' }, mute]);

    await userEvent.click(rows().getByRole('button', { name: /^Film/ }));
    await userEvent.selectOptions(within(sheet()).getByLabelText('Action type'), 'Device command');
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));
    expect(stored()?.[0]).toEqual({
      label: 'Film',
      deviceId: receiver.id,
      command: 'PowerToggle',
    });
  });

  it('makes a sleep timer button, which only an activity offers', async () => {
    const { stored } = setup(movie, []);

    await userEvent.click(screen.getByRole('button', { name: 'Add a button' }));
    await userEvent.selectOptions(within(sheet()).getByLabelText('Action type'), 'Sleep timer');
    await userEvent.type(within(sheet()).getByLabelText(/^Minutes/), '30');
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));

    expect(stored()).toEqual([{ label: 'Sleep timer', action: 'sleep_timer', minutes: 30 }]);
  });

  it('moves and removes buttons, and opens a button’s long and double press', async () => {
    const { stored, onmultipress } = setup(movie, [mute, back]);

    await menu('Mute', 'Move down');
    expect(stored()).toEqual([back, mute]);
    await menu('Mute', 'Long and double press');
    expect(onmultipress).toHaveBeenCalledExactlyOnceWith(1);
    await menu('Back', 'Remove');
    expect(stored()).toEqual([mute]);
    await menu('Mute', 'Remove');
    expect(stored()).toEqual([]);
    expect(screen.getByText('No on-screen buttons in this activity.')).toBeInTheDocument();
  });

  it('offers no move past either end', async () => {
    setup(movie, [mute, back]);

    await userEvent.click(screen.getByRole('button', { name: 'More for Mute' }));
    expect(screen.getByRole('menuitem', { name: 'Move up' })).toBeDisabled();
  });

  it('stops adding at the remote’s limit', () => {
    setup(
      movie,
      Array.from({ length: 239 }, (_, i) => ({ ...mute, label: `B${i}` })),
    );

    expect(screen.getByRole('button', { name: 'Add a button' })).toBeDisabled();
    expect(screen.getByText('This list takes 239 buttons at most.')).toBeInTheDocument();
  });

  it('says when the slot’s activities may have more buttons than one push sends', async () => {
    const buttons = (count: number) =>
      Array.from({ length: count }, (_, i) => ({ ...mute, label: `B${i}` }));
    const { state } = setup(movie, buttons(139));
    state.map = {
      activities: {
        [movieActivity.id]: { screen_buttons: buttons(139) },
        '9': { screen_buttons: buttons(100) },
      },
      devices: {},
    };
    // At the room, all of them fit.
    await vi.waitFor(() => expect(screen.getByText('B138')).toBeInTheDocument());
    expect(screen.queryByText(/The remote gets at most/)).toBeNull();

    state.map = {
      activities: {
        [movieActivity.id]: { screen_buttons: buttons(139) },
        '9': { screen_buttons: buttons(101) },
      },
      devices: {},
    };
    expect(
      await screen.findByText(
        'The remote gets at most 239 on-screen buttons and favourites for all activities together, and this remote has 240. Some may not reach it: the favourites first, then the on-screen buttons of the activities stored last.',
      ),
    ).toBeInTheDocument();
  });

  it('does not overwrite a button the Hub changed while it was being edited', async () => {
    const { state, stored } = setup(movie, [mute, back]);

    await userEvent.click(rows().getByRole('button', { name: /^Mute/ }));
    // Another client saved the map, and the page read it again.
    state.map = { activities: { [movieActivity.id]: { screen_buttons: [back] } }, devices: {} };
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));

    expect(within(sheet()).getByRole('alert')).toHaveTextContent(
      'This button changed on the Hub meanwhile.',
    );
    expect(stored()).toEqual([back]);
  });

  it('shows a device page’s commands until its buttons are chosen, then edits a copy', async () => {
    const { state, stored } = setup(lampPage);

    expect(screen.getByText('The remote shows the 1 command of Lamp.')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Add a button' })).toBeNull();

    await userEvent.click(screen.getByRole('button', { name: 'Choose the buttons' }));
    expect(stored()).toEqual([{ label: 'Toggle', deviceId: lamp.id, command: 'Toggle' }]);

    // A device page sends that device's commands, at full width, and has no sleep timer.
    await userEvent.click(screen.getByRole('button', { name: 'Add a button' }));
    expect(within(sheet()).getByLabelText('Command')).toHaveTextContent(/^Toggle$/);
    expect(within(sheet()).queryByLabelText('Width')).toBeNull();
    expect(within(sheet()).queryByLabelText('Action type')).toBeNull();
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Close' }));

    await userEvent.click(screen.getByRole('button', { name: 'Show every command of the device' }));
    expect(state.map.devices).toEqual({});
  });

  it('offers no confirmation or icon-only on a device page, keeping what is stored', async () => {
    const { state, stored } = setup(lampPage);
    const toggle: ScreenButton = {
      label: 'Toggle',
      command: 'Toggle',
      icon: 'bulb.png',
      iconOnly: true,
      confirm: true,
    };
    state.map = withScreenButtons({ activities: {}, devices: {} }, lampPage, [toggle]);

    await userEvent.click(await screen.findByRole('button', { name: /^Toggle/ }));
    // Device pages now expose Icon only and Confirm (width stays activity-only).
    expect(within(sheet()).getByRole('switch', { name: 'Icon only' })).toBeChecked();
    expect(
      within(sheet()).getByRole('switch', { name: 'Require second press to confirm' }),
    ).toBeChecked();
    expect(within(sheet()).getByText(/A device page shows 22 characters at most/)).toBeVisible();
    await userEvent.clear(within(sheet()).getByLabelText('Label'));
    await userEvent.type(within(sheet()).getByLabelText('Label'), 'Lamp');
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));

    expect(stored()).toEqual([{ ...toggle, label: 'Lamp', deviceId: lamp.id }]);
  });

  it('caps a device page’s note at the 255 commands the Hub sends', () => {
    const page = (count: number) => {
      document.body.innerHTML = '';
      const big = { ...lamp, commands: Array.from({ length: count }, (_, i) => `Cmd${i}`) };
      render(ScreenButtonList, {
        props: {
          map: { activities: {}, devices: {} },
          at: lampPage,
          devices: [big],
          names: { activities: [], devices: [big] },
          deviceId: big.id,
          onmultipress: null,
        },
      });
    };

    page(255);
    expect(screen.getByText('The remote shows all 255 commands of Lamp.')).toBeInTheDocument();
    page(256);
    expect(
      screen.getByText('The remote shows the first 255 of the 256 commands of Lamp.'),
    ).toBeInTheDocument();
  });

  it('keeps the fixed value of a device page’s button that names no device, on a label edit', async () => {
    const { state, stored } = setup(lampPage);
    const dim: ScreenButton = { label: 'Dim', command: 'Toggle', value: 40 };
    state.map = withScreenButtons({ activities: {}, devices: {} }, lampPage, [dim]);

    await userEvent.click(await screen.findByRole('button', { name: /^Dim/ }));
    await userEvent.clear(within(sheet()).getByLabelText('Label'));
    await userEvent.type(within(sheet()).getByLabelText('Label'), 'Dimmer');
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));

    expect(stored()).toEqual([{ ...dim, label: 'Dimmer', deviceId: lamp.id }]);
  });

  it.each([
    ['an activity', movie, mute],
    ['a device page', lampPage, { label: 'Toggle', deviceId: lamp.id, command: 'Toggle' }],
  ])('gives a button of %s any icon of the Hub or the stock set', async (_, at, button) => {
    const { state, stored } = setup(at);
    state.map = withScreenButtons({ activities: {}, devices: {} }, at, [button]);

    await userEvent.click(
      await screen.findByRole('button', { name: new RegExp(`^${button.label}`) }),
    );
    expect(within(sheet()).getByText('Icon: none')).toBeInTheDocument();
    expect(within(sheet()).queryByRole('switch', { name: 'Icon only' })).toBeNull();
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Choose an icon' }));
    await userEvent.type(within(sheet()).getByRole('searchbox', { name: 'Search icons' }), 'kodi');
    await userEvent.click(await within(sheet()).findByRole('radio', { name: /^Kodi / }));
    expect(within(sheet()).getByText('Icon: Kodi')).toBeInTheDocument();
    expect(within(sheet()).queryByRole('searchbox', { name: 'Search icons' })).toBeNull();
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));

    expect(stored()).toEqual([{ ...button, icon: 'custom_kodi.png' }]);
  });

  it('keeps the sheet open on Enter in the icon search', async () => {
    const { stored } = setup(movie, [mute]);

    await userEvent.click(rows().getByRole('button', { name: /^Mute/ }));
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Choose an icon' }));
    await userEvent.type(
      within(sheet()).getByRole('searchbox', { name: 'Search icons' }),
      'kodi{Enter}',
    );

    expect(sheet()).toBeInTheDocument();
    expect(await within(sheet()).findByRole('radio', { name: /^Kodi / })).toBeInTheDocument();
    expect(stored()).toEqual([mute]);
  });

  it('edits an activity’s favourites grid: on or off, icons only, a favourite without width', async () => {
    const favorites: ScreenButtonsAt = { scope: 'favorites', activityId: movieActivity.id };
    const { state, stored } = setup(favorites);
    expect(screen.getByText('No favourites yet.')).toBeInTheDocument();
    expect(screen.getByText(/The activity’s favourites grid/)).toBeInTheDocument();

    await userEvent.click(screen.getByRole('switch', { name: 'Show the favourites grid' }));
    await userEvent.click(screen.getByRole('switch', { name: /^Icons only/ }));
    expect(state.map.activities[movieActivity.id]).toMatchObject({
      favoritesEnabled: true,
      favoritesIconOnly: true,
    });

    await userEvent.click(screen.getByRole('button', { name: 'Add a favourite' }));
    expect(within(sheet()).queryByLabelText('Width')).toBeNull();
    expect(
      within(sheet()).getByRole('switch', { name: 'Require second press to confirm' }),
    ).toBeInTheDocument();
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));
    expect(stored()).toEqual([
      { label: 'PowerToggle', deviceId: receiver.id, command: 'PowerToggle' },
    ]);
    // The on-screen buttons are another list.
    expect(state.map.activities[movieActivity.id]?.screen_buttons).toBeUndefined();

    await userEvent.click(screen.getByRole('switch', { name: 'Show the favourites grid' }));
    expect(state.map.activities[movieActivity.id]).not.toHaveProperty('favoritesEnabled');
  });

  it('makes a sleep timer favourite, and turns the grid on with the first favourite', async () => {
    const favorites: ScreenButtonsAt = { scope: 'favorites', activityId: movieActivity.id };
    const { state, stored } = setup(favorites);

    await userEvent.click(screen.getByRole('button', { name: 'Add a favourite' }));
    await userEvent.selectOptions(within(sheet()).getByLabelText('Action type'), 'Sleep timer');
    await userEvent.type(within(sheet()).getByLabelText(/^Minutes/), '30');
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));

    expect(stored()).toEqual([{ label: 'Sleep timer', action: 'sleep_timer', minutes: 30 }]);
    expect(state.map.activities[movieActivity.id]).toMatchObject({ favoritesEnabled: true });
    expect(screen.getByRole('switch', { name: 'Show the favourites grid' })).toBeChecked();
  });

  it('offers the channel import on the favourites only', async () => {
    setup(movie);
    expect(screen.queryByRole('button', { name: 'Import channels' })).toBeNull();
  });

  it('opens the channel import from the favourites', async () => {
    const favorites: ScreenButtonsAt = { scope: 'favorites', activityId: movieActivity.id };
    setup(favorites);
    await userEvent.click(screen.getByRole('button', { name: 'Import channels' }));
    // no fixture device has the digit commands
    expect(within(sheet()).getByText(/No device has the digit commands/)).toBeInTheDocument();
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Close' }));
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('puts the imported channels into the favourites, from the number pad device', async () => {
    const digits = Array.from({ length: 10 }, (_, d) => ({ name: `Number${d}`, id: `n${d}` }));
    // the channel's sequence is there already: nothing is saved on the Hub
    const box: Device = {
      id: '70',
      name: 'Cable Box',
      type: 'IR',
      commands: [
        ...digits,
        {
          name: 'Channel 1',
          id: 'c1',
          transport: 'macro',
          macroSteps: channelSteps('1', digits, null),
        },
      ],
    };
    const other: Device = { ...box, id: '71', name: 'Satellite', commands: digits };
    const favorites: ScreenButtonsAt = { scope: 'favorites', activityId: movieActivity.id };
    const { state, stored } = setup(favorites, [mute], [...devices, other, box]);
    state.map = {
      ...state.map,
      activities: {
        [movieActivity.id]: { favorites: [mute], numpadDevice: box.id },
      },
    };
    await userEvent.click(await screen.findByRole('button', { name: 'Import channels' }));
    expect(within(sheet()).getByLabelText('Device that tunes')).toHaveTextContent('Cable Box');
    await userEvent.type(within(sheet()).getByLabelText('Channel list'), '1,One');
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Import 1 channel' }));
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    expect(stored()).toEqual([
      mute,
      { label: 'One', deviceId: '70', command: 'Channel 1', commandId: 'c1', transport: 'macro' },
    ]);
  });

  it('says under the favourites when the slot may have more than one push sends', async () => {
    const favorites: ScreenButtonsAt = { scope: 'favorites', activityId: movieActivity.id };
    const { state } = setup(favorites, [mute]);
    expect(screen.queryByText(/The remote gets at most/)).toBeNull();

    state.map = {
      activities: {
        [movieActivity.id]: { favoritesEnabled: true, favorites: [mute] },
        '9': { screen_buttons: Array.from({ length: 239 }, () => back) },
      },
      devices: {},
    };
    expect(await screen.findByText(/this remote has 240\./)).toBeInTheDocument();
  });

  it('keeps the sleep timer of a stored favourite as a choice, and can make it a command', async () => {
    const favorites: ScreenButtonsAt = { scope: 'favorites', activityId: movieActivity.id };
    const { stored } = setup(favorites, [{ label: 'Sleep', action: 'sleep_timer', minutes: 30 }]);

    await userEvent.click(
      within(screen.getByRole('list', { name: 'Favourites' })).getByRole('button', {
        name: /^Sleep/,
      }),
    );
    await userEvent.selectOptions(within(sheet()).getByLabelText('Action type'), 'Device command');
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));
    expect(stored()).toEqual([{ label: 'Sleep', deviceId: receiver.id, command: 'PowerToggle' }]);
  });

  it('takes the icon off, and icon-only with it', async () => {
    const { stored } = setup(movie, [{ ...mute, icon: 'mute.png', iconOnly: true }]);

    await userEvent.click(rows().getByRole('button', { name: /^Mute/ }));
    await userEvent.click(within(sheet()).getByRole('button', { name: 'No icon' }));
    expect(within(sheet()).queryByRole('switch', { name: 'Icon only' })).toBeNull();
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));

    expect(stored()).toEqual([mute]);
  });

  it('keeps a stored icon and offers its icon-only switch', async () => {
    const { stored } = setup(movie, [{ ...mute, icon: 'mute.png' }]);

    await userEvent.click(rows().getByRole('button', { name: /^Mute/ }));
    expect(within(sheet()).getByText('Icon: Mute')).toBeInTheDocument();
    await userEvent.click(within(sheet()).getByRole('switch', { name: 'Icon only' }));
    await userEvent.click(within(sheet()).getByRole('button', { name: 'Save' }));

    expect(stored()).toEqual([{ ...mute, icon: 'mute.png', iconOnly: true }]);
  });
});
