import { commandOf } from '../../lib/services/devices';
import type { LayoutButton } from '../../lib/services/remote-layouts';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { haValueSpec, nameWithStep } from '../devices/ha-value';
import {
  commandKeyName,
  bindingRepeats,
  isRoleCommand,
  type KeyBinding,
  type KeyBindings,
  type KeyColour,
  type KeyRole,
  type RemoteKey,
} from './keys';
import {
  isOldActivityDefault,
  LEGACY_SLOT_ROLES,
  legacyCaption,
  legacyDefaultGrid,
  sameCell,
} from './legacy-layout';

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

/** The colour a saved style is drawn in; undefined for the dark one, or one the app does not know. */
export const tintOf = (variant: unknown): KeyColour | undefined => TINTS.get(variant);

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
  // The fixed value of a Home Assistant slider or select (docs/API.md 12.4) goes with a Home
  // Assistant command only, as the legacy remote sends it (engine_views.js
  // `isHomeAssistantCommand`): another command would refuse a text or pass a number to a plugin.
  const homeAssistant =
    String(device.type).toLowerCase() === 'homeassistant' || command.transport === 'ha';
  const { value } = button;
  const by = homeAssistant && typeof button.by === 'number' ? button.by : undefined;
  const fixed = typeof value === 'number' || typeof value === 'string' ? value : undefined;
  const binding: KeyBinding = {
    device,
    command,
    ...(by !== undefined ? { by } : homeAssistant && fixed !== undefined && { value: fixed }),
  };
  // "+" and "-" of one slider are told apart by their step.
  const label =
    button.label || nameWithStep(command.name, haValueSpec(device, command, devices), by);
  return {
    label,
    binding,
    repeats: button.holdRepeat ?? bindingRepeats(binding, label, devices),
    tint: tintOf(button.variant),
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
 * Whether a cell is a key of the keypad that a legacy default put in that slot, unchanged: the
 * default of the scope's devices, or the older one of every device. Its device can differ from
 * the keypad's own (the legacy remote picks devices its own way), so it is told by its slot.
 */
export function legacyKeypadCell(
  scopeDevices: readonly Device[],
  devices: readonly Device[],
): (button: LayoutButton, slot: number) => boolean {
  const defaults = [legacyDefaultGrid(scopeDevices), legacyDefaultGrid(devices)];
  return (button, slot) => {
    const role = LEGACY_SLOT_ROLES.get(slot);
    return (
      role !== undefined &&
      !DEFAULT_ON_SCREEN.includes(role) &&
      defaults.some((grid) => sameCell(grid[slot], button))
    );
  };
}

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

/** Whether a cell is the key of its slot: saved as that key, or sending one of its commands. */
function isKeyCell(button: LayoutButton, slot: number, role: KeyRole): boolean {
  return (
    LEGACY_SLOT_ROLES.get(slot) === role &&
    (button[KEYPAD_KEY] === role || isRoleCommand(role, button.command))
  );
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
    if (keypadCell(button, slot) && button[KEYPAD_KEY] !== role) continue;
    if (!isKeyCell(button, slot, role)) continue;
    const binding = savedKey(button, devices)?.binding;
    if (!binding) continue;
    const label = savedKeyLabel(role, slot, button, binding.command);
    keys[role] = label === undefined ? binding : { ...binding, label };
  }
  return keys;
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

/** Whether a button that sends what a key does has a name or a colour the legacy default gives none. */
function isPersonal({ label, command, variant }: LayoutButton, role: KeyRole): boolean {
  const usual = legacyCaption(EDITABLE_KEYS.get(role) ?? -1);
  const name = label?.trim();
  return (
    (!!name && name !== usual?.label && name !== command) ||
    (tintOf(variant) !== undefined && variant !== usual?.variant)
  );
}

/**
 * The on-screen buttons the user saved in a legacy grid, in their order: those whose device and
 * command are still on the Hub (UI_INVENTORY 3.13), and none when the grid is still an older
 * legacy default, never edited.
 *
 * A layout saved by the legacy remote is the whole remote, keypad included
 * (engine_base.js `generateDefaultLayout`): a key a default layout put there (`keypadCell`,
 * legacyKeypadCell()) is left out, as are a cell that is the key of its slot, and one that only
 * repeats a key the remote has. A button with a name or a colour of the user's stays, whatever it
 * sends.
 */
export function savedButtons(
  grid: readonly (LayoutButton | null)[],
  devices: readonly Device[],
  bindings: KeyBindings,
  keypadCell: (button: LayoutButton, slot: number) => boolean = () => false,
): LayoutButton[] {
  if (isOldActivityDefault(grid, devices)) return [];
  // Power is the header's, which ends the activity: a button can send a device's.
  const placed = (Object.keys(bindings) as KeyRole[]).filter(
    (role) => bindings[role] && role !== 'power' && !DEFAULT_ON_SCREEN.includes(role),
  );
  return grid.flatMap((button, slot) => {
    if (!button || keypadCell(button, slot)) return [];
    const binding = savedKey(button, devices)?.binding;
    if (!binding) return [];
    const isKey = placed.some(
      (role) =>
        sameCommand(binding, bindings[role]!) &&
        (isKeyCell(button, slot, role) || !isPersonal(button, role)),
    );
    return isKey ? [] : [button];
  });
}
