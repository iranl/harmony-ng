import { commandOf } from '../../lib/services/devices';
import type { LayoutButton, RemoteLayout } from '../../lib/services/remote-layouts';
import type { Device, DeviceCommand } from '../../lib/services/types';
import {
  commandKeyName,
  holdRepeats,
  isRoleCommand,
  roleKey,
  type KeyBinding,
  type KeyBindings,
  type KeyColour,
  type KeyRole,
  type RemoteKey,
} from './keys';
import { isOldActivityDefault, LEGACY_SLOT_ROLES, legacyCaption } from './legacy-layout';

/**
 * The keys of the legacy default layout that the keypad and More keys do not have a place of
 * their own for: the activity's on-screen buttons when it has no saved layout, in the order of
 * their slots there.
 */
export const DEFAULT_ON_SCREEN: readonly KeyRole[] = [
  'input',
  'replay',
  'skip',
  'audio',
  'options',
  'subtitles',
  'previousChannel',
];

/** The colour of each saved style (`BUTTON_VARIANTS`); the dark one has none. */
const TINTS: ReadonlyMap<unknown, KeyColour> = new Map([
  ['primary', 'blue'],
  ['accent', 'green'],
  ['warning', 'yellow'],
  ['danger', 'red'],
]);

/**
 * A saved button as a key, or null when its device or its command is no longer on the Hub. Names
 * match as the legacy engine matched them; among one name on several transports of a combined
 * device, the command the button names by id.
 */
export function savedKey(button: LayoutButton, devices: readonly Device[]): RemoteKey | null {
  const device = devices.find(({ id }) => id === String(button.deviceId));
  if (!device || typeof button.command !== 'string') return null;
  const name = commandKeyName(button.command);
  const named = device.commands
    .map(commandOf)
    .filter((command) => commandKeyName(command.name) === name);
  const command =
    named.find(({ id }) => button.commandId !== undefined && String(id) === button.commandId) ??
    named[0];
  if (!command) return null;
  const label = button.label || command.name;
  // The fixed value of a Home Assistant slider or select (docs/API.md 12.4) goes with a Home
  // Assistant command only, as the legacy remote sends it (engine_views.js
  // `isHomeAssistantCommand`): another command would refuse a text or pass a number to a plugin.
  const homeAssistant =
    String(device.type).toLowerCase() === 'homeassistant' || command.transport === 'ha';
  const { value } = button;
  const fixed = typeof value === 'number' || typeof value === 'string' ? value : undefined;
  return {
    label,
    binding: { device, command, ...(homeAssistant && fixed !== undefined && { value: fixed }) },
    repeats: button.holdRepeat ?? holdRepeats(command, label),
    tint: TINTS.get(button.variant),
  };
}

/**
 * The keys a saved grid can change, with their slot in it (docs/UI_DESIGN.md 7.3): every key the
 * legacy default gives a slot, in slot order, but Power (the header's ends the activity) and the
 * default on-screen buttons, which are buttons like the others.
 */
export const EDITABLE_KEYS: ReadonlyMap<KeyRole, number> = new Map(
  [...LEGACY_SLOT_ROLES]
    .filter(([, role]) => role !== 'power' && !DEFAULT_ON_SCREEN.includes(role))
    .map(([slot, role]) => [role, slot]),
);

/** The field of a cell the editor saved as a key, naming the key (a legacy remote ignores it). */
export const KEYPAD_KEY = 'keypadKey';

/**
 * The caption of a key saved in its slot (docs/UI_DESIGN.md 7.3): the cell's label, else the
 * name of its command when that is none of the key's; undefined when the key keeps its role's
 * name and icon. The slot's caption in the legacy default (`MENU`) is no label of the admin's:
 * the editor keeps it there for the legacy remotes.
 */
export function savedKeyLabel(
  role: KeyRole,
  slot: number,
  button: LayoutButton,
  command: DeviceCommand,
): string | undefined {
  const label = button.label?.trim();
  if (label && label !== legacyCaption(slot)?.label) return label;
  return isRoleCommand(role, command.name) ? undefined : command.name;
}

/**
 * The keys a saved grid changes: a cell in a key's slot that the editor saved as that key, even
 * one like the legacy default's (which picks devices its own way), or one that is not the
 * default's (`keypadCell`) and sends one of the key's commands, as when the legacy remote's VOL +
 * was given another device. Any other button there (one the legacy remote put in a key's empty
 * slot) stays an on-screen button. A cell whose device or command is gone changes nothing. Each
 * key carries its caption when it is not its role's (savedKeyLabel()).
 */
export function savedKeypadKeys(
  grid: readonly (LayoutButton | null | undefined)[],
  devices: readonly Device[],
  keypadCell: (button: LayoutButton, slot: number) => boolean,
): KeyBindings {
  const keys: KeyBindings = {};
  for (const [role, slot] of EDITABLE_KEYS) {
    const button = grid[slot];
    if (!button) continue;
    const changed = !keypadCell(button, slot) && isRoleCommand(role, button.command);
    if (button[KEYPAD_KEY] !== role && !changed) continue;
    const binding = savedKey(button, devices)?.binding;
    if (!binding) continue;
    const label = savedKeyLabel(role, slot, button, binding.command);
    keys[role] = label === undefined ? binding : { ...binding, label };
  }
  return keys;
}

/**
 * The keys with those the saved grid changes over them, for a layout that is the whole remote
 * (given `keypadCell`); the keys as they are otherwise.
 */
export function withSavedKeys(
  bindings: KeyBindings,
  grid: readonly (LayoutButton | null | undefined)[] | undefined,
  devices: readonly Device[],
  keypadCell?: (button: LayoutButton, slot: number) => boolean,
): KeyBindings {
  return keypadCell && grid
    ? { ...bindings, ...savedKeypadKeys(grid, devices, keypadCell) }
    : bindings;
}

/**
 * Whether two keys send one command. A combined device can name two commands alike, one per
 * transport: their ids tell them apart.
 */
export function sameCommand(a: KeyBinding, b: KeyBinding): boolean {
  const { id: one } = a.command;
  const { id: other } = b.command;
  return (
    a.device.id === b.device.id &&
    a.command.name === b.command.name &&
    (one === undefined || other === undefined || String(one) === String(other))
  );
}

/** How a remote shows its on-screen buttons. */
export interface OnScreenOptions {
  /** The split layout: Playback has Replay and Skip, so More keys leaves them out. */
  split?: boolean;
  /** A key of the keypad left where a default layout put it (legacyKeypadCell()). */
  keypadCell?: (button: LayoutButton, slot: number) => boolean;
}

/** The default on-screen buttons a remote shows: Playback has Replay and Skip when split. */
const shownDefaults = (split: boolean): KeyRole[] =>
  DEFAULT_ON_SCREEN.filter((role) => !split || (role !== 'replay' && role !== 'skip'));

/**
 * The slots of a saved grid that are on-screen buttons: those whose device and command are still
 * on the Hub (UI_INVENTORY 3.13), in their order.
 *
 * A layout saved by the legacy remote is the whole remote, keypad included
 * (engine_base.js `generateDefaultLayout`): a button that sends what a key of the keypad, of
 * More keys or a colour key sends already is left out, so the buttons the user added remain.
 */
export function onScreenSlots(
  grid: readonly (LayoutButton | null | undefined)[],
  devices: readonly Device[],
  bindings: KeyBindings,
  { split = false, keypadCell = () => false }: OnScreenOptions = {},
): number[] {
  // Every role has a key of its own but the defaults shown, and Power: the header's Power ends
  // the activity.
  const defaults = shownDefaults(split);
  const placed = (Object.keys(bindings) as KeyRole[])
    .filter((role) => role !== 'power' && !defaults.includes(role))
    .flatMap((role) => bindings[role] ?? []);
  return grid.flatMap((button, slot) => {
    const binding =
      button && !keypadCell(button, slot) ? savedKey(button, devices)?.binding : undefined;
    return binding && !placed.some((other) => sameCommand(binding, other)) ? [slot] : [];
  });
}

/**
 * The activity's on-screen buttons (docs/UI_DESIGN.md 7.3, More keys): its saved layout's
 * buttons in their order (onScreenSlots()). A layout with none left, or none saved, gives the
 * buttons of the default layout instead.
 */
export function onScreenKeys(
  layout: RemoteLayout | undefined,
  devices: readonly Device[],
  bindings: KeyBindings,
  options: OnScreenOptions = {},
): RemoteKey[] {
  const grid = layout?.grid ?? [];
  const saved = isOldActivityDefault(grid, devices)
    ? []
    : onScreenSlots(grid, devices, bindings, options).flatMap(
        (slot) => savedKey(grid[slot]!, devices) ?? [],
      );
  return saved.length > 0 ? saved : defaultOnScreenKeys(bindings, options.split);
}

/** The on-screen buttons of a remote without a saved layout, or with none left in it. */
export function defaultOnScreenKeys(bindings: KeyBindings, split = false): RemoteKey[] {
  return shownDefaults(split)
    .filter((role) => bindings[role])
    .map((role) => roleKey(role, bindings));
}
