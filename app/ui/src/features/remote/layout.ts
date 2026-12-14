import { commandOf } from '../../lib/services/devices';
import type { LayoutButton, RemoteLayout } from '../../lib/services/remote-layouts';
import type { Device } from '../../lib/services/types';
import {
  bindingKey,
  commandKeyName,
  holdRepeats,
  roleKey,
  type KeyBindings,
  type KeyRole,
  type RemoteKey,
} from './keys';

/**
 * The keys of the legacy default layout that the keypad and More keys do not have a place of
 * their own for: the activity's on-screen buttons when it has no saved layout.
 */
const DEFAULT_ON_SCREEN: readonly KeyRole[] = [
  'input',
  'audio',
  'options',
  'subtitles',
  'previousChannel',
  'replay',
  'skip',
];

/**
 * A saved button as a key, or null when its device or its command is no longer on the Hub. Names
 * match as the legacy engine matched them; among one name on several transports of a combined
 * device, the command the button names by id.
 */
function savedKey(button: LayoutButton, devices: readonly Device[]): RemoteKey | null {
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
 * The activity's on-screen buttons (docs/UI_DESIGN.md 7.3, More keys): its saved layout's
 * buttons in their order, without those whose device or command is gone (UI_INVENTORY 3.13). A
 * layout with none left, or none saved, gives the buttons of the default layout instead.
 *
 * A layout saved by the legacy remote is the whole remote, keypad included
 * (engine_base.js `generateDefaultLayout`): a button that sends what a key of the keypad, of
 * More keys or a colour key sends already is left out, so the buttons the user added remain.
 */
export function onScreenKeys(
  layout: RemoteLayout | undefined,
  devices: readonly Device[],
  bindings: KeyBindings,
): RemoteKey[] {
  // Every role has a key of its own but these, and Power: the header's Power ends the activity.
  const placed = new Set(
    (Object.keys(bindings) as KeyRole[])
      .filter((role) => role !== 'power' && !DEFAULT_ON_SCREEN.includes(role))
      .flatMap((role) => bindings[role] ?? [])
      .map(bindingKey),
  );
  const saved = (layout?.grid ?? []).flatMap((button) => {
    const key = button && savedKey(button, devices);
    return key?.binding && !placed.has(bindingKey(key.binding)) ? [key] : [];
  });
  if (saved.length > 0) return saved;
  return DEFAULT_ON_SCREEN.filter((role) => bindings[role]).map((role) => roleKey(role, bindings));
}
