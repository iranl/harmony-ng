import { commandOf } from '../../lib/services/devices';
import type { LayoutButton, RemoteLayout } from '../../lib/services/remote-layouts';
import type { Device } from '../../lib/services/types';
import {
  commandKeyName,
  holdRepeats,
  roleKey,
  type KeyBinding,
  type KeyBindings,
  type KeyRole,
  type RemoteKey,
} from './keys';
import { isOldActivityDefault } from './legacy-layout';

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
  return {
    label,
    binding: { device, command },
    repeats: button.holdRepeat ?? holdRepeats(command, label),
  };
}

/**
 * Whether two keys send one command. A combined device can name two commands alike, one per
 * transport: their ids tell them apart.
 */
function sameCommand(a: KeyBinding, b: KeyBinding): boolean {
  const { id: one } = a.command;
  const { id: other } = b.command;
  return (
    a.device.id === b.device.id &&
    a.command.name === b.command.name &&
    (one === undefined || other === undefined || String(one) === String(other))
  );
}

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
  /** A key of the keypad left where a default layout put it (legacyKeypadCell()). */
  keypadCell: (button: LayoutButton, slot: number) => boolean = () => false,
): number[] {
  // Every role has a key of its own but these, and Power: the header's Power ends the activity.
  const placed = (Object.keys(bindings) as KeyRole[])
    .filter((role) => role !== 'power' && !DEFAULT_ON_SCREEN.includes(role))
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
  keypadCell?: (button: LayoutButton, slot: number) => boolean,
): RemoteKey[] {
  const grid = layout?.grid ?? [];
  const saved = isOldActivityDefault(grid, devices)
    ? []
    : onScreenSlots(grid, devices, bindings, keypadCell).flatMap(
        (slot) => savedKey(grid[slot]!, devices) ?? [],
      );
  return saved.length > 0 ? saved : defaultOnScreenKeys(bindings);
}

/** The on-screen buttons of a remote without a saved layout, or with none left in it. */
export function defaultOnScreenKeys(bindings: KeyBindings): RemoteKey[] {
  return DEFAULT_ON_SCREEN.filter((role) => bindings[role]).map((role) => roleKey(role, bindings));
}
