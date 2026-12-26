import { commandIndex, commandSlot } from '../../../lib/services/devices';
import type {
  Activity,
  Device,
  DeviceCommand,
  RemoteKeyPage,
  RemoteScreenButton,
  RemoteSlotMap,
} from '../../../lib/services/types';
import { isRecord } from '../../../lib/util/guards';
import { FAVORITES_OPTIONS, withActivityKey } from './binding-source';
import { commandTitle, haKind, REMOTE_COMMANDS_MAX } from '../../devices/devices';
import { bindingValueSpec, boundText, firstOffered } from '../../devices/ha-value';
import { actionKindOf, commandsOf, deviceById, fixedValue, withMinutes } from './button-map';

/**
 * The on-screen buttons of a touch remote (docs/API.md 7.6, docs/UI_INVENTORY.md 11.3.14, 11.3.21):
 * an activity's `screen_buttons` and its favourites grid (`favorites`), and a device page's
 * buttons, which without a list of its own shows every command of the device. Pure functions;
 * the components keep the state.
 */

/** One button: a device command or the sleep timer, with how the remote draws it. */
export type ScreenButton = RemoteScreenButton;

export type ScreenButtonsAt =
  | { scope: 'activity'; activityId: string }
  /** The activity's favourites grid: three a row, four rows a screen, scrolling past 12. */
  | { scope: 'favorites'; activityId: string }
  | { scope: 'device'; deviceId: string };

/** The activity's list that `at` names. */
const listKey = (at: ScreenButtonsAt) =>
  at.scope === 'favorites' ? 'favorites' : 'screen_buttons';

/** Entries of a configuration push (RF_BUTTON_LIST_MAX). */
const PUSH_ENTRIES = 255;
/**
 * The start, stop and Help keys the push puts first, at most: RF_BUTTON_TRIGGERS_MAX, plus the
 * PwrOff stop key the Hub adds when no activity maps it. Most slots send far fewer.
 */
const TRIGGER_KEYS = 16;
/**
 * The room the push leaves for on-screen buttons and favourites, of every activity of the slot
 * together, when it has every trigger key (rf_button_list.c): past it, some may not be sent, the
 * favourites first, then the on-screen buttons of the activities stored last.
 */
export const SLOT_SCREEN_ROOM = PUSH_ENTRIES - TRIGGER_KEYS;
/**
 * The legacy editor's limits for one list: an activity's buttons share the slot's room
 * ({@link SLOT_SCREEN_ROOM}), its favourites are 48 at most (docs/API.md 7.6), a device page
 * sends at most 255 commands (rf_config_push.c).
 */
export const MAX_SCREEN_BUTTONS = {
  activity: SLOT_SCREEN_ROOM,
  favorites: 48,
  device: REMOTE_COMMANDS_MAX,
} as const;
/**
 * The longest label the legacy editor takes, in characters (code points); the field's `maxlength`
 * counts UTF-16 units, so it stops a label of emoji earlier, which does no harm.
 */
export const MAX_LABEL_LENGTH = 32;

/** `text` cut to `MAX_LABEL_LENGTH` characters, never inside one (a lone surrogate is no JSON the Hub takes). */
const cutLabel = (text: string): string => Array.from(text).slice(0, MAX_LABEL_LENGTH).join('');

/**
 * The buttons stored for `at`: an activity without a list has none, a device page without one
 * has `null` (it shows the device's commands). An entry that is no object (a hand-edited map) is
 * kept in its place as an empty button, so the others keep their places on an activity, where a
 * press names the button by its place; the remote shows it as "Button", which sends nothing.
 */
export function storedScreenButtons(
  map: RemoteSlotMap,
  at: ScreenButtonsAt,
): ScreenButton[] | null {
  const entry =
    at.scope === 'device' ? map.devices?.[at.deviceId] : map.activities?.[at.activityId];
  const list = isRecord(entry) ? entry[listKey(at)] : undefined;
  if (!Array.isArray(list)) return at.scope === 'device' ? null : [];
  return list.map((item: unknown) => (isRecord(item) ? (item as ScreenButton) : {}));
}

/**
 * The on-screen buttons and favourites the push sends for the slot, of every activity together,
 * in the order the Hub sends them: past {@link SLOT_SCREEN_ROOM}, the last ones do not reach the
 * remote. Favourites count only where they are on.
 */
export function slotScreenEntries(map: RemoteSlotMap): number {
  const objects = (list: unknown) => (Array.isArray(list) ? list.filter(isRecord).length : 0);
  return Object.values(map.activities ?? {}).reduce((sum, entry) => {
    if (!isRecord(entry)) return sum;
    // Counted as the push sends them, even where the remote shows no grid.
    const favorites = sentOn(entry, 'enabled') ? objects(entry['favorites']) : 0;
    return sum + objects(entry['screen_buttons']) + favorites;
  }, 0);
}

/**
 * What the remote shows on a device page without a list of its own: each command of the device, the
 * first 255 (rf_config_push.c). A Home Assistant device's have their labels, its sliders first
 * (docs/HARMONY_RF_PROTOCOL.md 5.3): a list started from them changes nothing on the remote yet.
 */
export function deviceScreenButtons(device: Device | null): ScreenButton[] {
  if (!device) return [];
  const sent = commandsOf(device).slice(0, MAX_SCREEN_BUTTONS.device);
  // Drawn greyed, one that is no longer exported is an ordinary row there.
  const slider = (command: DeviceCommand) =>
    device.type === 'HomeAssistant' &&
    haKind(device, command, []) === 'slider' &&
    command.ha?.exported !== false;
  return [...sent.filter(slider), ...sent.filter((command) => !slider(command))].map((command) => ({
    label: commandTitle(device, command, []),
    deviceId: String(device.id),
    command: command.name,
    ...commandSlot(command),
  }));
}

/**
 * The map with `at`'s list set; `null` gives a device page back the device's commands. An
 * activity's list goes through withActivityKey(), so the fallback entry stays the one the Hub
 * reads; the first favourite turns the grid on, as the Hub sends none while it is off.
 */
export function withScreenButtons(
  map: RemoteSlotMap,
  at: ScreenButtonsAt,
  list: ScreenButton[] | null,
): RemoteSlotMap {
  if (at.scope !== 'device') {
    const first = at.scope === 'favorites' && !storedScreenButtons(map, at)?.length;
    const next = withActivityKey(map, at.activityId, listKey(at), list ?? []);
    return first && list?.length ? withFavoritesOption(next, at.activityId, 'enabled', true) : next;
  }
  const devices = { ...map.devices };
  const page: RemoteKeyPage = { ...devices[at.deviceId] };
  delete page.screen_buttons;
  if (list !== null) devices[at.deviceId] = { ...page, screen_buttons: list };
  else if (Object.keys(page).length > 0) devices[at.deviceId] = page;
  else delete devices[at.deviceId];
  return { ...map, devices };
}

/**
 * The map after `change` edits `at`'s list. A device page without a list of its own starts from
 * the device's commands, as the remote shows them, so the edit keeps the others.
 */
export function changeScreenButtons(
  map: RemoteSlotMap,
  at: ScreenButtonsAt,
  devices: readonly Device[],
  change: (list: ScreenButton[]) => ScreenButton[],
): RemoteSlotMap {
  const start =
    storedScreenButtons(map, at) ??
    deviceScreenButtons(at.scope === 'device' ? deviceById(devices, at.deviceId) : null);
  return withScreenButtons(map, at, change(start));
}

/** The device a new button of the activity starts on: its first one, else the Hub's first. */
export function newButtonDevice(
  activityId: string,
  activities: readonly Activity[],
  devices: readonly Device[],
): string {
  const own = activities.find((activity) => String(activity.id) === activityId)?.deviceIds ?? [];
  const first = own.find((id) => deviceById(devices, id) !== null) ?? devices[0]?.id;
  return first === undefined ? '' : String(first);
}

export type ScreenButtonWidth = '100' | '50' | '33';

/** A button's width as the Hub draws it (rf_button_list.c, parse_btn_width()). */
export function widthOf(button: ScreenButton): ScreenButtonWidth {
  const { width } = button;
  if (typeof width === 'string') {
    if (width.startsWith('50') || width.toLowerCase() === 'half') return '50';
    if (width.startsWith('33') || width.toLowerCase() === 'third') return '33';
  } else if (typeof width === 'number' && Number.isFinite(width)) {
    const value = Math.trunc(width);
    if ((value >= 40 && value < 80) || value === 1) return '50';
    if ((value >= 20 && value < 40) || value === 2) return '33';
  }
  return '100';
}

/**
 * What the editor makes a button do on a tap. The Hub runs more on a screen button
 * (`dispatch_screen_stage()` in rf_keymap.c: an activity, Off, help, a layer...); the editor
 * offers none of those, and `kept` leaves such an action as stored.
 */
export type ScreenButtonAction = 'command' | 'sleep_timer' | 'kept';

/** The fields of the button editor. */
export interface ScreenButtonForm {
  label: string;
  action: ScreenButtonAction;
  deviceId: string;
  /** The command's place among the device's: one name can be on two transports. */
  commandIndex: string;
  /** The fixed value of a Home Assistant slider or select (docs/API.md 12.4); empty for none. */
  value: string;
  /** Empty opens the remote's Sleep Timer screen; 0 cancels the timer. */
  sleepMinutes: string | number;
  width: ScreenButtonWidth;
  /** The icon's file, as the Hub stores it (a stock or an uploaded icon); empty for none. */
  icon: string;
  iconOnly: boolean;
  confirm: boolean;
}

export const isSleepTimer = (button: ScreenButton): boolean => button.action === 'sleep_timer';

/** Whether a button does something the editor does not offer, such as starting an activity. */
export function keepsAction(button: ScreenButton): boolean {
  const kind = actionKindOf(button);
  return kind !== 'command' && kind !== 'sleep_timer';
}

/** The editor's fields for `button`; a new one points at `deviceId`'s first command. */
export function screenButtonForm(
  button: ScreenButton,
  devices: readonly Device[],
  deviceId: string,
): ScreenButtonForm {
  // The Hub reads `targetDevice` when a button has no `deviceId` (rf_keymap.c).
  const target = button.deviceId ?? button.targetDevice ?? deviceId;
  const device = deviceById(devices, target);
  const index = button.command ? commandIndex(commandsOf(device), button) : firstOffered(device);
  return {
    label: button.label ?? '',
    action: keepsAction(button) ? 'kept' : isSleepTimer(button) ? 'sleep_timer' : 'command',
    deviceId: target,
    commandIndex: index >= 0 ? String(index) : '',
    value: button.command
      ? boundText(bindingValueSpec(deviceById(devices, target), button, devices), button)
      : '',
    sleepMinutes: button.minutes === undefined ? '' : String(button.minutes),
    width: widthOf(button),
    icon: button.icon ?? '',
    iconOnly: Boolean(button.iconOnly),
    confirm: Boolean(button.confirm),
  };
}

const TARGET_FIELDS = [
  'action',
  'type',
  'deviceId',
  'targetDevice',
  'command',
  'commandId',
  'transport',
  'plugin',
  'minutes',
  'value',
  'by',
  'activityId',
  'targetActivity',
  'layer',
  'on',
  'off',
  'script',
] as const;

/**
 * The button the form describes, keeping what the editor does not show (its long and
 * double press, an action it does not offer); `null` while it
 * names no command. An empty label takes the command's title (a Home Assistant command's label, else
 * its name), or `sleepLabel` for the sleep timer.
 */
export function screenButtonFromForm(
  form: ScreenButtonForm,
  button: ScreenButton,
  devices: readonly Device[],
  sleepLabel: string,
  /** A device page's device, which a button of the page that names none is on. */
  pageDeviceId?: string,
  /** True when the chosen command has its own icon (used when the button has none). */
  hasCommandIcon = false,
): ScreenButton | null {
  const next: ScreenButton = { ...button };
  if (form.action !== 'kept') for (const field of TARGET_FIELDS) delete next[field];
  // A kept action has no name to give an empty label: the stored label stays.
  let name = button.label ?? '';
  if (form.action === 'sleep_timer') {
    name = sleepLabel;
    next.action = 'sleep_timer';
    Object.assign(next, withMinutes(form.sleepMinutes));
  } else if (form.action === 'command') {
    const commands = commandsOf(deviceById(devices, form.deviceId));
    const index = Number(form.commandIndex);
    const command = commands[index];
    if (!form.deviceId || form.commandIndex === '' || !command) return null;
    // A fixed value (docs/API.md 12.4) is its command's only, the same one of a name on two
    // transports. A device page's button that names no device is the page's, as the Hub reads it.
    const stored = { ...button, deviceId: button.deviceId ?? button.targetDevice ?? pageDeviceId };
    const target = { deviceId: form.deviceId, command: command.name, ...commandSlot(command) };
    Object.assign(
      next,
      target,
      fixedValue(
        devices,
        target,
        stored.deviceId === form.deviceId && commandIndex(commands, button) === index
          ? stored
          : null,
        form.value,
      ),
    );
    name = commandTitle(deviceById(devices, form.deviceId)!, command, devices);
  }
  next.label = cutLabel(form.label.trim() || name);
  if (form.width === '100') delete next.width;
  else if (widthOf(button) !== form.width) next.width = form.width;
  if (form.icon) next.icon = form.icon;
  else delete next.icon;
  // The remote leaves the label out only for a button that has an icon to show.
  if (form.iconOnly && (form.icon || hasCommandIcon)) next.iconOnly = true;
  else delete next.iconOnly;
  if (form.confirm) next.confirm = true;
  else delete next.confirm;
  return next;
}

export type FavoritesOption = keyof typeof FAVORITES_OPTIONS;

/** Whether the push sends the switch as on (rf_button_list.c): the first name present decides. */
function sentOn(entry: Record<string, unknown>, option: FavoritesOption): boolean {
  const [name, older] = FAVORITES_OPTIONS[option];
  return (entry[name] ?? entry[older]) === true;
}

/**
 * Whether the activity's favourites grid has the switch on, as the remote ends up showing it: it
 * shows the grid by the editor's name alone (rf_config_push.c), so an older `favorites_enabled`
 * counts as off; icons only follows the push.
 */
export function favoritesOption(
  map: RemoteSlotMap,
  activityId: string,
  option: FavoritesOption,
): boolean {
  const entry = map.activities?.[activityId];
  if (!isRecord(entry)) return false;
  return option === 'enabled'
    ? entry[FAVORITES_OPTIONS.enabled[0]] === true
    : sentOn(entry, option);
}

/** The map with the switch set under the editor's name, the older one cleared. */
export function withFavoritesOption(
  map: RemoteSlotMap,
  activityId: string,
  option: FavoritesOption,
  on: boolean,
): RemoteSlotMap {
  const [name, older] = FAVORITES_OPTIONS[option];
  const cleared = withActivityKey(map, activityId, older, null);
  return withActivityKey(cleared, activityId, name, on || null);
}
