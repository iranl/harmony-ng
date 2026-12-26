import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent, { type UserEvent } from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import { routerContext } from '../../lib/router/context';
import { createRouter } from '../../lib/router/router.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import { InventoryStore, type InventoryHttp } from '../../lib/services/inventory.svelte';
import type { RemoteLayout } from '../../lib/services/remote-layouts';
import type { Device } from '../../lib/services/types';
import {
  lamp,
  movieActivity,
  radioActivity,
  receiver,
  remoteDevicesFixture,
  tv,
} from '../../test/fixtures/remote';
import { activityHarness } from '../../test/harness/activity-hub.svelte';
import { holdNextCall } from '../../test/mock-hub-http';
import { legacyDefaultGrid } from './legacy-layout';
import type { WebKey, WebLayout } from './web-layout';
import WebRemoteEditor from './WebRemoteEditor.svelte';

const MOVIE = 'web_activity_1101';
const RADIO = 'web_activity_1102';
const stops: (() => void)[] = [];

/** The editor opened on "Watch a Movie", in a window with room for its panel beside the remote. */
async function setup({
  layouts = {},
  devices = remoteDevicesFixture,
  width = 1440,
  id = movieActivity.id,
  maps = {},
}: {
  layouts?: Record<string, unknown>;
  devices?: Device[];
  width?: number;
  id?: string;
  /** The button maps of the paired remotes, by slot. */
  maps?: Record<string, unknown>;
} = {}) {
  vi.stubGlobal('matchMedia', (query: string) =>
    Object.assign(new EventTarget(), {
      matches: width >= Number(/min-width: (\d+)px/.exec(query)![1]),
    }),
  );
  const harness = activityHarness();
  stops.push(harness.stop);
  let file = { layouts: layouts as Record<string, RemoteLayout> };
  harness.http.get.mockImplementation(async (path: string) => {
    if (path === '/api/inventory') return { devices: structuredClone(devices) };
    if (path === '/api/ui-remote-layout') return structuredClone(file);
    if (path === '/api/rf/status') {
      const slots = Object.keys(maps).map((slot) => ({
        slot: Number(slot),
        active: true,
        model: 'elite',
        model_name: 'Harmony Elite',
      }));
      return { slots };
    }
    if (path.startsWith('/api/rf-mapping')) {
      const map = maps[path.split('=')[1]!];
      if (map instanceof Error) throw map;
      return structuredClone(map);
    }
    return { activities: [movieActivity, radioActivity], currentId: '-1', state: 0 };
  });
  harness.http.post.mockImplementation(async (path: string, body?: unknown) => {
    if (path === '/api/ui-remote-layout') file = structuredClone(body) as typeof file;
    return { success: true, ok: true };
  });
  const router = createRouter();
  const back = vi.spyOn(router, 'back').mockImplementation(() => undefined);
  const show = vi.fn();
  render(WebRemoteEditor, {
    props: {
      params: { id },
      control: harness.control,
      hub: harness.hub,
      inventory: new InventoryStore(harness.http as unknown as InventoryHttp, harness.hub),
      http: harness.http as unknown as HubHttpClient,
      snackbar: { show },
    },
    context: routerContext(router),
  });
  await screen.findByRole('button', { name: 'Add a section' });
  const posts = (path: string) => harness.http.post.mock.calls.filter(([sent]) => sent === path);
  return {
    ...harness,
    router,
    back,
    show,
    user: userEvent.setup(),
    sends: () => posts('/api/ir-send').map(([, body]) => body),
    saves: () => posts('/api/ui-remote-layout'),
    stored: () => file.layouts,
    /** Another client's save; the Hub names the file unless it is an older one. */
    elsewhere: (next: Record<string, unknown>) => (file = { layouts: next as typeof file.layouts }),
  };
}

const button = (name: string | RegExp, scope: HTMLElement = document.body) =>
  within(scope).getByRole('button', { name });
/** What is at a place of the remote, by its name. */
const at = (place: string) => document.querySelector(`[data-place="${place}"]`)!;
const nameAt = (place: string) => at(place).getAttribute('aria-label') ?? at(place).textContent;
const sectionOf = (layouts: Record<string, RemoteLayout>, name: string, section: number) =>
  (layouts[name] as unknown as WebLayout).sections[section]!;

describe('the web remote’s editor', () => {
  beforeEach(() => setLocale('en'));
  afterEach(() => {
    for (const stop of stops.splice(0)) stop();
    vi.unstubAllGlobals();
  });

  it('names what each key sends, and selects it instead of sending', async () => {
    const { user, sends } = await setup();

    await user.click(button('Mute, AV Receiver, Mute'));
    expect(button('Mute, AV Receiver, Mute')).toHaveAttribute('aria-pressed', 'true');
    expect(screen.getByRole('heading', { name: 'Mute' })).toHaveFocus();
    expect(screen.getByText('AV Receiver › Mute · found by name')).toBeInTheDocument();
    expect(sends()).toEqual([]);

    await user.click(button('Try it'));
    expect(sends()).toEqual([expect.objectContaining({ deviceId: receiver.id, command: 'Mute' })]);
  });

  it('gives a key another command, a name and a colour, and saves the web record alone', async () => {
    const grid = legacyDefaultGrid([receiver]);
    const { user, back, saves, stored } = await setup({ layouts: { activity_1101: { grid } } });

    await user.click(button('Rewind, Streaming Box, Rewind'));
    await user.click(button('Lamp'));
    await user.click(screen.getByRole('option', { name: 'Toggle' }));
    expect(nameAt('slot-0-0')).toBe('Toggle, Lamp, Toggle');
    await user.type(screen.getByLabelText('Label'), 'Light');
    await user.selectOptions(screen.getByLabelText('Style'), 'Green');
    expect(saves()).toEqual([]);

    await user.click(button('Save'));
    await waitFor(() => expect(back).toHaveBeenCalledWith('/remote'));
    expect(stored()['activity_1101']).toEqual({ grid });
    expect(sectionOf(stored(), MOVIE, 0).keys[0]).toEqual({
      key: 'rewind',
      deviceId: lamp.id,
      command: 'Toggle',
      label: 'Light',
      variant: 'accent',
    });
  });

  it('copies the keys of a paired remote as one change, to undo and to save', async () => {
    const bind = (command: string) => ({ action: 'device_cmd', deviceId: tv.id, command });
    const { user, show, saves, stored } = await setup({
      maps: {
        '1': { activities: { '1101': { VolumeMute: bind('Red'), Back: bind('Yellow') } } },
        '3': { activities: { '1101': { VolumeMute: bind('Blue'), Back: bind('Green') } } },
        // Nothing to copy from.
        '4': { activities: {} },
      },
    });
    expect(nameAt('key-mute')).toBe('Mute, Living Room TV, Red');
    await user.click(button('Copy from'));
    const sheet = within(screen.getByRole('dialog', { name: 'Copy to the web remote' }));
    expect(sheet.getAllByRole('option').map((option) => option.textContent)).toEqual([
      'Slot 1 · Harmony Elite',
      'Slot 3 · Harmony Elite',
    ]);
    // The first one is followed already.
    expect(await sheet.findByRole('alert')).toHaveTextContent('Nothing to copy');
    await user.click(sheet.getByRole('button', { name: 'Copy' }));
    expect(show).not.toHaveBeenCalled();

    await user.selectOptions(sheet.getByLabelText('Copy from'), '3');
    expect(sheet.getByText(/will change/)).toHaveTextContent('2 keys will change: Mute, Back');
    await user.click(sheet.getByRole('button', { name: 'Copy' }));
    expect(screen.queryByRole('dialog')).toBeNull();
    expect(nameAt('key-mute')).toBe('Blue, Living Room TV, Blue');
    expect(nameAt('slot-below-1')).toBe('Green, Living Room TV, Green');
    expect(saves()).toEqual([]);

    await user.click(button('Undo'));
    expect(nameAt('key-mute')).toBe('Mute, Living Room TV, Red');
    expect(button('Undo')).toBeDisabled();
    await user.click(button('Redo'));
    await user.click(button('Save'));
    await waitFor(() => expect(saves()).toHaveLength(1));
    const { block } = stored()[MOVIE] as unknown as WebLayout;
    expect(block.keys).toEqual({ mute: { deviceId: tv.id, command: 'Blue' } });
    expect(block.below[1]).toEqual({ key: 'back', deviceId: tv.id, command: 'Green' });
  });

  describe('with the copy sheet open', () => {
    const mute = (command: string) => ({
      activities: { '1101': { VolumeMute: { action: 'device_cmd', deviceId: tv.id, command } } },
    });
    const open = async (user: UserEvent) => {
      await user.click(button('Copy from'));
      return within(screen.getByRole('dialog', { name: 'Copy to the web remote' }));
    };

    it('copies nothing while the map of a paired remote cannot be read, and says why', async () => {
      const maps: Record<string, unknown> = { '1': new Error('offline'), '3': mute('Blue') };
      const { user, show } = await setup({ maps });
      const sheet = await open(user);
      expect(await sheet.findByRole('alert')).toHaveTextContent(
        'The paired remotes could not be read: offline',
      );
      await user.click(sheet.getByRole('button', { name: 'Copy' }));
      expect(show).not.toHaveBeenCalled();

      // Read again as it opens: slot 1 comes first, so slot 3's key is one to copy.
      await user.click(sheet.getByRole('button', { name: 'Close' }));
      maps['1'] = mute('Red');
      const again = await open(user);
      await user.selectOptions(await again.findByLabelText('Copy from'), '3');
      expect(await again.findByText(/will change/)).toHaveTextContent('1 key will change: Mute');
    });

    it('says so when the only map was emptied since', async () => {
      const maps: Record<string, unknown> = { '1': mute('Red') };
      const { user } = await setup({ maps });
      maps['1'] = { activities: {} };
      const sheet = await open(user);
      expect(await sheet.findByRole('alert')).toHaveTextContent('Nothing copied');
    });

    it('drops the read of an earlier opening', async () => {
      const { user, http } = await setup({ maps: { '1': mute('Red'), '3': mute('Blue') } });
      const fail = holdNextCall(http.get, new Error('offline'));
      const first = await open(user);
      await user.click(first.getByRole('button', { name: 'Close' }));
      const sheet = await open(user);
      await user.selectOptions(sheet.getByLabelText('Copy from'), '3');
      expect(await sheet.findByText(/will change/)).toBeVisible();
      fail();
      await new Promise((resolve) => setTimeout(resolve, 0));
      expect(sheet.queryByRole('alert')).toBeNull();
    });

    it('drops the late answer of an earlier opening', async () => {
      const { user, http } = await setup({ maps: { '1': mute('Red'), '3': mute('Blue') } });
      let answer: (value: unknown) => void = () => {};
      http.get.mockImplementationOnce(() => new Promise((done) => (answer = done)) as never);
      const first = await open(user);
      await user.click(first.getByRole('button', { name: 'Close' }));
      const sheet = await open(user);
      await user.selectOptions(sheet.getByLabelText('Copy from'), '3');
      expect(await sheet.findByText(/will change/)).toBeVisible();
      // No remote was paired when the first opening asked.
      answer({ slots: [] });
      await new Promise((resolve) => setTimeout(resolve, 20));
      expect(sheet.getByText(/will change/)).toBeVisible();
      expect(sheet.queryByRole('alert')).toBeNull();
    });

    it('waits for the maps again at the next opening', async () => {
      const { user, http } = await setup({ maps: { '1': mute('Red'), '3': mute('Blue') } });
      const first = await open(user);
      await user.selectOptions(first.getByLabelText('Copy from'), '3');
      expect(await first.findByText(/will change/)).toBeVisible();
      await user.click(first.getByRole('button', { name: 'Close' }));
      const answer = holdNextCall(http.get);
      const sheet = await open(user);
      await user.selectOptions(sheet.getByLabelText('Copy from'), '3');
      expect(sheet.queryByText(/will change/)).toBeNull();
      answer();
      expect(await sheet.findByText(/will change/)).toBeVisible();
    });

    it('leaves the remote behind it alone on Ctrl+Z', async () => {
      const { user } = await setup({ maps: { '1': mute('Red') } });
      await user.click(button('Add a section'));
      const sheet = await open(user);
      await user.click(sheet.getByLabelText('Copy from'));
      await user.keyboard('{Control>}z{/Control}');
      await user.click(sheet.getByRole('button', { name: 'Close' }));
      expect(button('Undo')).toBeEnabled();
      await user.keyboard('{Control>}z{/Control}');
      expect(button('Undo')).toBeDisabled();
    });
  });

  it('offers no copy without a paired remote that has a map', async () => {
    await setup({ maps: { '1': { activities: {} } } });
    expect(screen.queryByRole('button', { name: 'Copy from' })).toBeNull();
  });

  it('undoes and redoes each change, a typed label as one, and says what came back', async () => {
    const { user } = await setup();
    expect(button('Undo')).toBeDisabled();
    await user.click(at('slot-0-0'));
    await user.type(screen.getByLabelText('Label'), 'Slower');
    await user.click(button('Remove'));
    expect(nameAt('slot-0-0')).toBe('Empty slot, Playback, place 1');
    expect(at('slot-0-0')).toHaveFocus();

    await user.click(button('Undo'));
    expect(nameAt('slot-0-0')).toBe('Slower, Streaming Box, Rewind');
    expect(screen.getByText('Slower, Playback, place 1')).toHaveAttribute('aria-live', 'polite');
    await user.keyboard('{Control>}z{/Control}');
    expect(nameAt('slot-0-0')).toBe('Rewind, Streaming Box, Rewind');
    expect(button('Undo')).toBeDisabled();
    expect(button('Save')).toBeDisabled();
    await user.keyboard('{Control>}{Shift>}z{/Shift}{/Control}');
    expect(nameAt('slot-0-0')).toBe('Slower, Streaming Box, Rewind');
  });

  it('moves a key without dragging, keeps it selected and goes back to it with Escape', async () => {
    const { user } = await setup();
    await user.click(at('slot-0-0'));
    expect(button('Move earlier')).toHaveAttribute('aria-disabled', 'true');
    await user.click(button('Move later'));
    expect(nameAt('slot-0-1')).toBe('Rewind, Streaming Box, Rewind');
    expect(screen.getByText('Rewind, Playback, place 2')).toHaveAttribute('aria-live', 'polite');
    expect(button('Move later')).toHaveFocus();

    await user.selectOptions(screen.getByLabelText('Section'), 'Colour keys');
    expect(nameAt('slot-3-4')).toBe('Rewind, Streaming Box, Rewind');
    expect(nameAt('slot-0-1')).toMatch(/^Empty slot/);
    await user.keyboard('{Escape}');
    expect(at('slot-3-4')).toHaveFocus();
  });

  it('fills an empty slot with a key that is not shown, or any command', async () => {
    const { user } = await setup();
    await user.click(at('slot-0-0'));
    await user.click(button('Remove'));
    await user.click(at('slot-0-0'));
    await user.click(button('Rewind'));
    expect(nameAt('slot-0-0')).toBe('Rewind, Streaming Box, Rewind');
    expect(button('Undo')).toBeEnabled();

    await user.click(at('slot-4-3'));
    await user.click(button('Lamp'));
    await user.click(screen.getByRole('option', { name: 'Toggle' }));
    expect(nameAt('slot-4-3')).toBe('Toggle, Lamp, Toggle');
  });

  it('adds, names, moves and removes a section, and hides the block', async () => {
    const { user, stored } = await setup();
    const { length } = document.querySelectorAll('[data-place^="section-"]');
    await user.click(button('Add a section'));
    await user.type(screen.getByLabelText('Section title'), 'My lights');
    expect(nameAt(`section-${length}`)?.trim()).toBe('My lights');
    await user.click(button('Move earlier'));
    expect(nameAt(`section-${length - 1}`)?.trim()).toBe('My lights');
    await user.click(button('Remove the section and its keys'));
    expect(screen.queryByRole('button', { name: 'My lights' })).toBeNull();

    await user.click(button('Arrows and volume'));
    await user.click(screen.getByRole('switch', { name: 'Show in this activity' }));
    expect(screen.queryByRole('button', { name: /^Mute,/ })).toBeNull();
    expect(button('Arrows and volume')).toBeInTheDocument();
    await user.click(button('Save'));
    await waitFor(() => expect(stored()[MOVIE]).toMatchObject({ block: { hidden: true } }));
  });

  it('edits the three places below the arrows as slots, and moves keys in and out', async () => {
    const { user, stored } = await setup();
    const places = () => [0, 1, 2].map((slot) => nameAt(`slot-below-${slot}`)!.split(',')[0]);
    expect(places()).toEqual(['Home', 'Back', 'Exit']);

    await user.click(at('slot-below-0'));
    expect(screen.getByLabelText('Section')).toHaveDisplayValue('Below the arrows');
    await user.type(screen.getByLabelText('Label'), 'Start');
    await user.selectOptions(screen.getByLabelText('Style'), 'Green');
    await user.selectOptions(screen.getByLabelText('Hold to repeat'), 'Always repeat');
    await user.click(button('Move later'));
    expect(places()).toEqual(['Back', 'Start', 'Exit']);
    expect(screen.getByText('Start, Below the arrows, place 2')).toHaveAttribute('aria-live');
    await user.click(button('Move later'));
    expect(button('Move later')).toHaveAttribute('aria-disabled', 'true');

    // Full, the row is offered to its own keys only.
    await user.click(at('slot-0-0'));
    const options = () => [...screen.getByLabelText<HTMLSelectElement>('Section').options];
    expect(options()[0]).toHaveTextContent('Playback');
    await user.click(at('slot-below-0'));
    await user.selectOptions(screen.getByLabelText('Section'), 'Playback');
    expect(nameAt('slot-below-0')).toBe('Empty slot, Below the arrows, place 1');
    await user.click(at('slot-0-0'));
    await user.selectOptions(screen.getByLabelText('Section'), 'Below the arrows');
    expect(places()).toEqual(['Rewind', 'Exit', 'Start']);

    await user.click(at('slot-below-1'));
    await user.click(button('Remove'));
    expect(at('slot-below-1')).toHaveFocus();
    await user.click(button('Undo'));
    expect(places()).toEqual(['Rewind', 'Exit', 'Start']);
    await user.click(button('Redo'));
    await user.click(at('slot-below-2'));
    await user.click(button('Reset to default'));
    expect(places()).toEqual(['Rewind', 'Empty slot', 'Home']);
    await user.click(button('Undo'));

    await user.click(button('Save'));
    await waitFor(() =>
      expect(stored()[MOVIE]).toMatchObject({
        block: {
          below: [
            { key: 'rewind' },
            null,
            { key: 'home', label: 'Start', variant: 'accent', holdRepeat: true },
          ],
        },
      }),
    );
  });

  it('shows Home that no device has, to be given a command', async () => {
    const { user } = await setup({ id: radioActivity.id });
    expect(nameAt('slot-below-0')).toBe('Home, No command');
    await user.click(at('slot-below-0'));
    await user.click(button('Lamp'));
    await user.click(screen.getByRole('option', { name: 'Toggle' }));
    expect(nameAt('slot-below-0')).toBe('Toggle, Lamp, Toggle');
  });

  it('hides the three places with the block, keeps them, and offers their keys in the grid', async () => {
    const { user, stored } = await setup();
    const block = () => button('Arrows and volume');
    const show = () => screen.getByRole('switch', { name: 'Show in this activity' });
    await user.click(block());
    await user.click(show());
    expect(at('slot-below-0')).toBeNull();

    await user.click(at('slot-4-3'));
    await user.click(button('Back'));
    expect(nameAt('slot-4-3')).toMatch(/^Back,/);
    await user.click(block());
    await user.click(show());
    // The key put in the grid stays there; the others are back in their places.
    expect([0, 1, 2].map((slot) => nameAt(`slot-below-${slot}`)!.split(',')[0])).toEqual([
      'Home',
      'Empty slot',
      'Exit',
    ]);
    await user.click(button('Save'));
    await waitFor(() =>
      expect(stored()[MOVIE]).toMatchObject({
        block: { hidden: false, below: [{ key: 'home' }, null, { key: 'exit' }] },
      }),
    );
  });

  it('leaves every key of an older record in its slot when something else is changed', async () => {
    const nav = { preset: 'navigation', keys: [{ key: 'back' }, null, { key: 'exit' }], later: 2 };
    const record = { block: { later: 1 }, sections: [nav], later: 3 };
    const { user, stored } = await setup({ layouts: { [MOVIE]: record } });
    await user.click(button('Mute, AV Receiver, Mute'));
    await user.type(screen.getByLabelText('Label'), 'M');
    await user.click(button('Save'));
    await waitFor(() =>
      expect(stored()[MOVIE]).toEqual({
        ...record,
        block: { later: 1, keys: { mute: { label: 'M' } }, below: [null, null, null] },
      }),
    );
  });

  it('keeps the draft of each activity, and one Save writes them all', async () => {
    const { user, stored } = await setup();
    await user.click(at('slot-0-0'));
    await user.click(button('Remove'));
    await user.selectOptions(screen.getByLabelText('Activity'), 'Radio');
    await user.click(button('Mute, AV Receiver, Mute'));
    await user.type(screen.getByLabelText('Label'), 'Quiet');
    // An undo shows the activity it changes.
    await user.click(button('Undo'));
    await user.click(button('Undo'));
    expect(screen.getByLabelText('Activity')).toHaveValue(movieActivity.id);
    await user.click(button('Redo'));
    await user.click(button('Redo'));
    expect(screen.getByLabelText('Activity')).toHaveValue(radioActivity.id);

    await user.click(button('Save'));
    await waitFor(() => expect(Object.keys(stored()).sort()).toEqual([MOVIE, RADIO]));
    expect(stored()[RADIO]).toMatchObject({ block: { keys: { mute: { label: 'Quiet' } } } });
  });

  it('goes back to the app’s default whatever the legacy layout, and can undo it', async () => {
    const grid = [{ deviceId: lamp.id, command: 'Toggle', label: 'Lamp' }];
    const { user, stored } = await setup({ layouts: { activity_1101: { grid } } });
    expect(button('Lamp, Lamp, Toggle')).toBeInTheDocument();
    await user.click(button('Back to the default'));
    expect(screen.queryByRole('button', { name: 'Lamp, Lamp, Toggle' })).toBeNull();
    await user.click(button('Undo'));
    expect(button('Lamp, Lamp, Toggle')).toBeInTheDocument();
    await user.click(button('Redo'));
    await user.click(button('Save'));
    await waitFor(() => expect(stored()).toEqual({ activity_1101: { grid }, [MOVIE]: {} }));
  });

  it('keeps a key whose device is gone until it is removed, and unknown fields', async () => {
    const gone: WebKey = { deviceId: '9', command: 'Fire', label: 'Fire' };
    const record = { later: 1, sections: [{ title: 'Mine', keys: [gone, { key: 'hologram' }] }] };
    const { user, stored } = await setup({ layouts: { [MOVIE]: record } });
    expect(nameAt('slot-0-0')).toBe('Fire, No command');
    expect(nameAt('slot-0-1')).toBe('hologram, No command');
    await user.click(at('slot-0-0'));
    expect(screen.getByText(/^Sends nothing:/)).toBeInTheDocument();

    await user.click(at('slot-0-2'));
    await user.click(button('Mute, AV Receiver, Mute'));
    await user.type(screen.getByLabelText('Label'), 'M');
    await user.click(button('Save'));
    await waitFor(() => expect(stored()[MOVIE]).toMatchObject({ ...record, block: {} }));
  });

  it('edits a key of the app’s as the plain one when its command is gone, stored as it was until then', async () => {
    const gone = { deviceId: '9', command: 'Netflix', label: 'Netflix', variant: 'danger' };
    const keys = [
      { key: 'guide', ...gone },
      { key: 'info', ...gone },
    ];
    const { user, stored } = await setup({ layouts: { [MOVIE]: { sections: [{ keys }] } } });
    expect(nameAt('slot-0-0')).toBe('Guide, Living Room TV, Guide');
    await user.click(at('slot-0-0'));
    expect(screen.getByText('Living Room TV › Guide · found by name')).toBeInTheDocument();
    expect(screen.getByLabelText('Label')).toHaveValue('');
    expect(screen.getByLabelText('Style')).toHaveDisplayValue('Dark');

    await user.type(screen.getByLabelText('Label'), 'TV guide');
    expect(nameAt('slot-0-0')).toBe('TV guide, Living Room TV, Guide');
    await user.click(button('Save'));
    await waitFor(() => expect(stored()).toHaveProperty(`${MOVIE}.sections.0.keys.0.label`));
    expect(sectionOf(stored(), MOVIE, 0).keys).toEqual([
      { key: 'guide', label: 'TV guide' },
      { key: 'info', ...gone },
    ]);
  });

  describe('the fixed value of a Home Assistant command (docs/API.md 12.4)', () => {
    const lounge: Device = {
      id: '21',
      name: 'Lounge',
      type: 'HomeAssistant',
      commands: [
        { name: 'Brightness', kind: 'slider', ha: { key: 'brightness' } },
        { name: 'Input', kind: 'select', options: ['TV', 'HDMI 2'], ha: { key: 'input' } },
      ],
    };
    /** Its first command is a select: a value left over would fit it. */
    const hall: Device = {
      id: '22',
      name: 'Hall',
      type: 'HomeAssistant',
      commands: [{ name: 'Scene', kind: 'select', options: ['60', 'Movie'], ha: { key: 'scene' } }],
    };
    const level = () => screen.getByRole('spinbutton', { name: 'Value (%)' });
    const undo = () => button('Undo');

    /** The panel of a button that sends Brightness. */
    async function open(fields: WebKey = {}) {
      const brightness = { deviceId: '21', command: 'Brightness' };
      const keys = [
        { ...brightness, ...fields },
        { ...brightness, value: 0.2 },
      ];
      const harness = await setup({
        devices: [...remoteDevicesFixture, lounge, hall],
        layouts: { [MOVIE]: { sections: [{ keys }] } },
      });
      await harness.user.click(at('slot-0-0'));
      const saved = async () => {
        await harness.user.click(button('Save'));
        await waitFor(() => expect(harness.saves()).toHaveLength(1));
        return sectionOf(harness.stored(), MOVIE, 0).keys[0];
      };
      return { ...harness, saved };
    }

    it('is dropped with another command, and with another device’s', async () => {
      const { user, saved } = await open();
      await user.type(level(), '60');
      await user.click(screen.getByRole('option', { name: 'Input' }));
      expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
      await user.click(undo());
      expect(level()).toHaveValue(60);

      await user.click(button('Hall'));
      await user.click(screen.getByRole('option', { name: 'Scene' }));
      expect(screen.getByRole('combobox', { name: 'Value' })).toHaveValue('');
      expect(await saved()).toEqual({ deviceId: '22', command: 'Scene' });
    });

    it('stays as it is stored when only the label changes', async () => {
      const { user, saved } = await open({ value: 0.3333 });
      expect(level()).toHaveValue(33.3);
      await user.type(screen.getByLabelText('Label'), 'Dim');
      expect(await saved()).toMatchObject({ label: 'Dim', value: 0.3333 });
    });

    it('keeps the level as it is typed, says when it is out of range, and stores none then', async () => {
      const { user, saved } = await open();
      await user.type(level(), '12.5');
      expect(level()).toHaveValue(12.5);
      await user.clear(level());
      await user.type(level(), '150');
      expect(level()).toHaveValue(150);
      expect(level()).toHaveAccessibleDescription(/0 to 100/);
      expect(level()).toBeInvalid();

      // The text is that of what is selected, and follows undo and redo.
      await user.click(at('slot-0-1'));
      expect(level()).toHaveValue(20);
      await user.type(level(), '0');
      expect(level()).toHaveValue(200);
      await user.click(undo());
      expect(level()).toHaveValue(20);
      await user.click(at('slot-0-0'));
      expect(level()).toHaveValue(null);
      await user.type(level(), '40');
      await user.click(undo());
      expect(level()).toHaveValue(null);
      await user.click(button('Redo'));
      expect(level()).toHaveValue(40);

      await user.type(level(), '0');
      expect(await saved()).toEqual({ deviceId: '21', command: 'Brightness' });
    });
  });

  it('leaves Ctrl+Z to the command search, whose text is not of the remote', async () => {
    const { user } = await setup();
    await user.click(button('Mute, AV Receiver, Mute'));
    await user.type(screen.getByLabelText('Label'), 'Quiet');
    const search = screen.getByRole('combobox', { name: 'Search commands' });
    await user.type(search, 'vol');
    await user.keyboard('{Control>}z{/Control}');
    expect(button('Quiet, AV Receiver, Mute')).toBeInTheDocument();

    await user.click(screen.getByLabelText('Label'));
    await user.keyboard('{Control>}z{/Control}');
    expect(button('Mute, AV Receiver, Mute')).toBeInTheDocument();
  });

  it.each([
    ['Ctrl+Y', '{Control>}y{/Control}'],
    ['Ctrl+Shift+Z', '{Control>}{Shift>}z{/Shift}{/Control}'],
    ['Cmd+Shift+Z', '{Meta>}{Shift>}z{/Shift}{/Meta}'],
  ])('redoes with %s', async (_keys, pressed) => {
    const { user } = await setup();
    await user.click(button('Mute, AV Receiver, Mute'));
    await user.type(screen.getByLabelText('Label'), 'Quiet');
    await user.click(button('Undo'));
    expect(button('Mute, AV Receiver, Mute')).toBeInTheDocument();
    await user.keyboard(pressed);
    expect(button('Quiet, AV Receiver, Mute')).toBeInTheDocument();
  });

  it('drops the records of deleted activities, but not while the Hub is out of reach', async () => {
    const old = { web_activity_9: {}, activity_9: {}, web_device_9: {} };
    const { user, push, stored } = await setup({ layouts: old });
    push({ connection: 'unreachable' });
    await user.click(at('slot-0-0'));
    await user.click(button('Remove'));
    await user.click(button('Save'));
    await waitFor(() => expect(stored()).toHaveProperty(MOVIE));
    expect(stored()).toHaveProperty('web_activity_9');

    push({ connection: 'connected' });
    await user.click(at('slot-0-1'));
    await user.click(button('Remove'));
    await user.click(button('Save'));
    await waitFor(() => expect(stored()).not.toHaveProperty('web_activity_9'));
    expect(Object.keys(stored()).sort()).toEqual(['activity_9', MOVIE, 'web_device_9']);
  });

  it('asks before it replaces a change made elsewhere, and Reload takes it', async () => {
    const theirs = { [MOVIE]: { sections: [{ title: 'Theirs', keys: [] }] } };
    const { user, elsewhere, saves, back } = await setup();
    await user.click(at('slot-0-0'));
    await user.click(button('Remove'));
    elsewhere(theirs);
    await user.click(button('Save'));
    const dialog = await screen.findByRole('alertdialog', {
      name: 'Replace the change made elsewhere?',
    });
    await user.click(button('Keep editing', dialog));
    expect(saves()).toEqual([]);

    await user.click(button('Reload'));
    expect(await screen.findByRole('button', { name: 'Theirs' })).toBeInTheDocument();
    expect(button('Save')).toBeDisabled();
    expect(back).not.toHaveBeenCalled();
  });

  it('stays open with its changes when the Hub refuses the save', async () => {
    const { user, http, back, show } = await setup();
    await user.click(at('slot-0-0'));
    await user.click(button('Remove'));
    http.post.mockRejectedValueOnce(new Error('No space left'));
    await user.click(button('Save'));
    await waitFor(() =>
      expect(show).toHaveBeenCalledWith(
        'Could not save the web remote: No space left',
        expect.anything(),
      ),
    );
    expect(back).not.toHaveBeenCalled();
    expect(button('Save')).toBeEnabled();
  });

  it('takes the way out the user chose while it saves', async () => {
    const { user, http, router, back } = await setup();
    await user.click(at('slot-0-0'));
    await user.click(button('Remove'));
    const answer = holdNextCall(http.post);
    await user.click(button('Save'));
    expect(router.saving).toBe(true);
    void router.navigate('/devices');
    expect(router.leaveHeld).toBe(true);
    answer();
    await waitFor(() => expect(router.path).toBe('/devices'));
    expect(back).not.toHaveBeenCalled();
  });

  it('has the panel in a sheet on a smaller window, which gives the focus back', async () => {
    const { user } = await setup({ width: 390 });
    expect(screen.queryByRole('heading', { name: 'Nothing selected' })).toBeNull();
    await user.click(at('slot-0-0'));
    const sheet = screen.getByRole('dialog', { name: 'Rewind' });
    await user.click(button('Move later', sheet));
    await user.keyboard('{Escape}');
    await waitFor(() => expect(screen.queryByRole('dialog')).toBeNull());
    await waitFor(() => expect(at('slot-0-1')).toHaveFocus());

    await user.click(at('slot-0-1'));
    await user.click(button('Remove', screen.getByRole('dialog', { name: 'Rewind' })));
    await waitFor(() => expect(at('slot-0-1')).toHaveFocus());
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('says when the activity is not on the Hub', async () => {
    await expect(setup({ id: '404' })).rejects.toThrow();
    expect(button('Cancel')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Add a section' })).toBeNull();
  });
});
