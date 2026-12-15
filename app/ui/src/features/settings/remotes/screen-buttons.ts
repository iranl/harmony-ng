import { commandIndex, commandSlot } from '../../../lib/services/devices';
import type {
  Activity,
  Device,
  RemoteKeyBinding,
  RemoteSlotMap,
} from '../../../lib/services/types';
import { isRecord } from '../../../lib/util/guards';
import { commandsOf, deviceById, keptValue, withMinutes } from './button-map';

/**
 * The on-screen buttons of a touch remote (docs/API.md 7.6, docs/UI_INVENTORY.md 11.3.14): an
 * activity's `screen_buttons`, and a device page's, which without a list of its own shows every
 * command of the device. Pure functions; the components keep the state.
 */

/** One button: a device command or the sleep timer, with how the remote draws it. */
export interface ScreenButton extends RemoteKeyBinding {
  icon?: string;
  /** `half`, `third`, `50` or `33`; anything else is the full width. */
  width?: string | number;
  /** No label when the button has an icon. */
  iconOnly?: boolean;
}

export type ScreenButtonsAt =
  { scope: 'activity'; activityId: string } | { scope: 'device'; deviceId: string };

/**
 * The legacy editor's limits: a configuration push carries 255 entries per remote, and an
 * activity keeps room for its start and stop keys.
 */
export const MAX_SCREEN_BUTTONS = { activity: 240, device: 255 } as const;
/** The longest label the legacy editor takes. */
export const MAX_LABEL_LENGTH = 32;

/**
 * The buttons stored for `at`: an activity without a list has none, a device page without one
 * has `null` (it shows the device's commands). An entry that is no object, which the Hub skips
 * without moving the others, is kept in its place as an empty button.
 */
export function storedScreenButtons(
  map: RemoteSlotMap,
  at: ScreenButtonsAt,
): ScreenButton[] | null {
  const entry =
    at.scope === 'activity' ? map.activities?.[at.activityId] : map.devices?.[at.deviceId];
  const list = isRecord(entry) ? entry['screen_buttons'] : undefined;
  if (!Array.isArray(list)) return at.scope === 'activity' ? [] : null;
  return list.map((item: unknown) => (isRecord(item) ? (item as ScreenButton) : {}));
}

/** What the Hub shows on a device page without a list of its own: each command of the device. */
export function deviceScreenButtons(device: Device | null): ScreenButton[] {
  if (!device) return [];
  return commandsOf(device).map((command) => ({
    label: command.name,
    deviceId: String(device.id),
    command: command.name,
    ...commandSlot(command),
  }));
}

/** The map with `at`'s list set; `null` gives a device page back the device's commands. */
export function withScreenButtons(
  map: RemoteSlotMap,
  at: ScreenButtonsAt,
  list: ScreenButton[] | null,
): RemoteSlotMap {
  if (at.scope === 'activity') {
    const activities = { ...map.activities };
    activities[at.activityId] = { ...activities[at.activityId], screen_buttons: list ?? [] };
    return { ...map, activities };
  }
  // A device page holds key bindings and this list, which its type has no room for.
  const devices: Record<string, Record<string, unknown>> = { ...map.devices };
  const page: Record<string, unknown> = { ...devices[at.deviceId] };
  delete page['screen_buttons'];
  if (list !== null) devices[at.deviceId] = { ...page, screen_buttons: list };
  else if (Object.keys(page).length > 0) devices[at.deviceId] = page;
  else delete devices[at.deviceId];
  return { ...map, devices: devices as RemoteSlotMap['devices'] };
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

export function widthOf(button: ScreenButton): ScreenButtonWidth {
  const width = String(button.width ?? '').toLowerCase();
  if (width === 'half' || width === '50') return '50';
  if (width === 'third' || width === '33') return '33';
  return '100';
}

/** What a button does on a tap, as the Hub runs it (rf_keymap.c). */
export type ScreenButtonAction = 'command' | 'sleep_timer';

/** The fields of the button editor. */
export interface ScreenButtonForm {
  label: string;
  action: ScreenButtonAction;
  deviceId: string;
  /** The command's place among the device's: one name can be on two transports. */
  commandIndex: string;
  /** Empty opens the remote's Sleep Timer screen; 0 cancels the timer. */
  sleepMinutes: string | number;
  width: ScreenButtonWidth;
  iconOnly: boolean;
  confirm: boolean;
}

export const isSleepTimer = (button: ScreenButton): boolean => button.action === 'sleep_timer';

/** The editor's fields for `button`; a new one points at `deviceId`'s first command. */
export function screenButtonForm(
  button: ScreenButton,
  devices: readonly Device[],
  deviceId: string,
): ScreenButtonForm {
  const target = button.deviceId ?? deviceId;
  const commands = commandsOf(deviceById(devices, target));
  const index = button.command ? commandIndex(commands, button) : commands.length > 0 ? 0 : -1;
  return {
    label: button.label ?? '',
    action: isSleepTimer(button) ? 'sleep_timer' : 'command',
    deviceId: target,
    commandIndex: index >= 0 ? String(index) : '',
    sleepMinutes: button.minutes === undefined ? '' : String(button.minutes),
    width: widthOf(button),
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
] as const;

/**
 * The button the form describes, keeping what the editor does not show (its icon, its long and
 * double press, the fixed value of its command); `null` while it names no command. An empty label takes the command's name, or
 * `sleepLabel` for the sleep timer.
 */
export function screenButtonFromForm(
  form: ScreenButtonForm,
  button: ScreenButton,
  devices: readonly Device[],
  sleepLabel: string,
): ScreenButton | null {
  const next: ScreenButton = { ...button };
  for (const field of TARGET_FIELDS) delete next[field];
  let name = sleepLabel;
  if (form.action === 'sleep_timer') {
    next.action = 'sleep_timer';
    Object.assign(next, withMinutes(form.sleepMinutes));
  } else {
    const command = commandsOf(deviceById(devices, form.deviceId))[Number(form.commandIndex)];
    if (!form.deviceId || form.commandIndex === '' || !command) return null;
    Object.assign(
      next,
      { deviceId: form.deviceId, command: command.name },
      commandSlot(command),
      // A fixed value (docs/API.md 12.4) stays with its command only.
      keptValue(button, form.deviceId, command.name),
    );
    name = command.name;
  }
  next.label = (form.label.trim() || name).slice(0, MAX_LABEL_LENGTH);
  if (form.width === '100') delete next.width;
  else if (widthOf(button) !== form.width) next.width = form.width;
  if (form.iconOnly) next.iconOnly = true;
  else delete next.iconOnly;
  if (form.confirm) next.confirm = true;
  else delete next.confirm;
  return next;
}
