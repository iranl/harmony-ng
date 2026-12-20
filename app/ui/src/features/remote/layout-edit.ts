import { commandIndex, commandOf, commandSlot } from '../../lib/services/devices';
import type { LayoutButton } from '../../lib/services/remote-layouts';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { formValue, haValueSpec, valueText } from '../devices/ha-value';
import { isRoleCommand, roleLabel, type KeyBinding, type KeyBindings, type KeyRole } from './keys';
import { DEFAULT_ON_SCREEN, EDITABLE_KEYS, KEYPAD_KEY, savedKey } from './layout';
import { LEGACY_SLOT_ROLES, legacyCaption, legacyDefaultGrid, sameCell } from './legacy-layout';

/**
 * The on-screen buttons editor (docs/UI_INVENTORY.md 3.07 to 3.13): edits the legacy 5 by 8 grid
 * an activity's or a device's layout is stored as, so the legacy remotes keep reading it. Pure
 * functions; the editor keeps the state.
 */

/** The legacy grid's slots: every saved grid has exactly these, or the legacy remote drops it. */
export const GRID_SLOTS = 40;

/** The legacy button styles (`editBtnVariant`): dark, cyan accent, green, orange, red. */
export const BUTTON_VARIANTS = ['', 'primary', 'accent', 'warning', 'danger'] as const;
export type ButtonVariant = (typeof BUTTON_VARIANTS)[number];

/** Hold to repeat (`editBtnHoldRepeat`): as the command says, always, never. */
export type HoldRepeat = 'auto' | 'on' | 'off';

export type Grid = (LayoutButton | null)[];

/** What a scope's layout falls back to: the default, and how to tell the default's cells. */
export interface DefaultLayout {
  /** The default grid; a draft equal to it is saved as no layout at all. */
  grid: () => Grid;
  /** A grid an older legacy remote saved as its default, never edited. */
  isDefault?: (grid: readonly (LayoutButton | null)[]) => boolean;
  /** A key of the keypad still where the default put it: kept for the legacy remotes, unlisted. */
  keypadCell?: (button: LayoutButton, slot: number) => boolean;
}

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
 * The default grid of the editor: the legacy default for the legacy remotes, its on-screen
 * buttons being those More keys shows without a saved layout (their device, command and name),
 * each in its legacy slot.
 */
export function defaultGrid(scopeDevices: readonly Device[], bindings: KeyBindings): Grid {
  const grid = legacyDefaultGrid(scopeDevices);
  for (const [slot, role] of LEGACY_SLOT_ROLES) {
    if (!DEFAULT_ON_SCREEN.includes(role)) continue;
    const binding = bindings[role];
    grid[slot] = binding
      ? {
          deviceId: binding.device.id,
          command: binding.command.name,
          ...commandSlot(binding.command),
          label: roleLabel(role),
        }
      : null;
  }
  return grid;
}

/**
 * The grid to edit, from the one stored: the default when none is stored, it has no button, or
 * it is still the default (engine_base.js `loadLayout`). A button whose device or command is no
 * longer on the Hub is cleared (3.13); `dropped` counts them, and a grid left empty is the default.
 */
export function editableGrid(
  stored: unknown,
  devices: readonly Device[],
  fallback: DefaultLayout,
): { grid: Grid; dropped: number } {
  const saved = Array.isArray(stored) ? (stored as unknown[]) : [];
  const buttons = saved.map((cell) => (isButton(cell) ? cell : null));
  if (!buttons.some(Boolean) || fallback.isDefault?.(buttons)) {
    return { grid: fallback.grid(), dropped: 0 };
  }
  let dropped = 0;
  const grid = Array.from({ length: GRID_SLOTS }, (_, slot) => {
    const button = buttons[slot] ?? null;
    if (button && !savedKey(button, devices)) {
      dropped += 1;
      return null;
    }
    return button;
  });
  return { grid: grid.some(Boolean) ? grid : fallback.grid(), dropped };
}

function isButton(cell: unknown): cell is LayoutButton {
  return (
    cell !== null &&
    typeof cell === 'object' &&
    typeof (cell as LayoutButton).command === 'string' &&
    (cell as LayoutButton).command !== ''
  );
}

const KEY_SLOTS = new Set(EDITABLE_KEYS.values());

/**
 * A free slot for a button, other than `except`: one that is no key's before one that is, so that
 * the slot of a key the default left empty stays the key's; null when every slot is taken.
 */
function freeSlot(grid: Grid, except?: number): number | null {
  const free = grid.flatMap((cell, slot) => (cell === null && slot !== except ? [slot] : []));
  return free.find((slot) => !KEY_SLOTS.has(slot)) ?? free[0] ?? null;
}

/** The grid with `button` in `slot`, or in a free slot; null when every slot is taken. */
export function withButton(grid: Grid, slot: number | null, button: LayoutButton): Grid | null {
  const at = slot ?? freeSlot(grid);
  if (at === null) return null;
  return grid.map((cell, index) => (index === at ? button : cell));
}

/**
 * The grid with `cell` in the slot of a key: a key saved by the editor, or the default's cell
 * back. An on-screen button there (`displaced`) moves to a free slot first; null when none is.
 * Any other cell there is replaced: the default's, a key's, or a button More keys does not show
 * because it sends what another key sends already.
 */
export function withKey(
  grid: Grid,
  slot: number,
  cell: LayoutButton | null,
  displaced: boolean,
): Grid | null {
  let next = grid;
  if (displaced) {
    const to = freeSlot(grid, slot);
    if (to === null) return null;
    next = grid.map((each, index) => (index === to ? grid[slot]! : each));
  }
  return next.map((each, index) => (index === slot ? cell : each));
}

/**
 * The cell a key's editor starts from: the one saved for it, else what the key sends now in the
 * legacy default's style. A key that sends nothing starts on `deviceId`, with no command. The
 * slot's legacy caption is left out, so the label field holds the admin's own only; asKey() puts
 * it back.
 */
export function keyCell(
  slot: number,
  saved: LayoutButton | null,
  binding: KeyBinding | undefined,
  deviceId: string,
): LayoutButton {
  const caption = legacyCaption(slot);
  if (saved) {
    if (saved.label === undefined || saved.label !== caption?.label) return saved;
    const own = { ...saved };
    delete own.label;
    return own;
  }
  const variant = { variant: caption?.variant ?? '' };
  return binding
    ? {
        deviceId: binding.device.id,
        command: binding.command.name,
        ...commandSlot(binding.command),
        ...variant,
      }
    : { deviceId, command: '', ...variant };
}

/**
 * The cell the editor saves for a key: the button the form made, named as that key. Without a
 * label of the admin's, a key that sends one of its role's commands gets the slot's legacy
 * caption back (`MENU`), as the legacy default gave it; one that sends another command gets none,
 * so the legacy remote shows the command's name, as the keypad does (savedKeyLabel()).
 */
export function asKey(button: LayoutButton, role: KeyRole): LayoutButton {
  const { label: own, ...cell } = button;
  const slot = EDITABLE_KEYS.get(role);
  const label =
    own ||
    (slot !== undefined && isRoleCommand(role, button.command)
      ? legacyCaption(slot)?.label
      : undefined);
  return { ...cell, ...(label && { label }), [KEYPAD_KEY]: role };
}

/** The grid with `slot` cleared (3.11). */
export const withoutButton = (grid: Grid, slot: number): Grid =>
  grid.map((cell, index) => (index === slot ? null : cell));

/**
 * The grid with the button of `slots[index]` swapped with the next shown one before or after it:
 * the slots between them (keys the keypad has) stay where they are.
 */
export function moved(grid: Grid, slots: readonly number[], index: number, by: -1 | 1): Grid {
  const from = slots[index];
  const to = slots[index + by];
  if (from === undefined || to === undefined) return grid;
  return grid.map((cell, slot) => (slot === from ? grid[to]! : slot === to ? grid[from]! : cell));
}

/** The fields of the button editor (3.08 to 3.10). */
export interface LayoutButtonForm {
  deviceId: string;
  /** The command's place among the device's: one name can be on two transports. */
  commandIndex: string;
  /** The fixed value of a Home Assistant slider or select (docs/API.md 12.4); empty for none. */
  value: string;
  label: string;
  variant: ButtonVariant;
  holdRepeat: HoldRepeat;
}

const commandsOf = (devices: readonly Device[], id: string): DeviceCommand[] =>
  devices.find((device) => device.id === id)?.commands.map(commandOf) ?? [];

/** The editor's fields for `button`; a new one starts on `deviceId`'s first command. */
export function layoutButtonForm(
  button: LayoutButton | null,
  devices: readonly Device[],
  deviceId: string,
): LayoutButtonForm {
  const target = button ? String(button.deviceId) : deviceId;
  const commands = commandsOf(devices, target);
  // The command the remote sends for it: names match as the legacy engine matched them.
  const sent = button ? savedKey(button, devices)?.binding?.command : undefined;
  const index = sent
    ? commandIndex(commands, { command: sent.name, ...commandSlot(sent) })
    : button || commands.length === 0
      ? -1
      : 0;
  const variant = BUTTON_VARIANTS.find((each) => each === (button?.variant ?? '')) ?? '';
  const device = devices.find((each) => each.id === target);
  return {
    deviceId: target,
    commandIndex: index >= 0 ? String(index) : '',
    value:
      button && index >= 0
        ? valueText(haValueSpec(device, commands[index], devices), button.value)
        : '',
    label: button?.label ?? '',
    variant,
    holdRepeat: button?.holdRepeat === undefined ? 'auto' : button.holdRepeat ? 'on' : 'off',
  };
}

/** The command the form names; undefined while it names none. */
export function formCommand(
  form: LayoutButtonForm,
  devices: readonly Device[],
): DeviceCommand | undefined {
  return form.commandIndex === ''
    ? undefined
    : commandsOf(devices, form.deviceId)[Number(form.commandIndex)];
}

const SLOT_FIELDS = ['commandId', 'transport', 'plugin'] as const;

/**
 * The button the form describes, keeping what the editor does not show; null while it names no
 * command. A Home Assistant slider or select takes the value field's (docs/API.md 12.4). An empty label, an auto hold and the dark style are left out, as the legacy remote
 * reads them: the command's name, the command's own repeat, no style.
 */
export function layoutButtonFromForm(
  form: LayoutButtonForm,
  button: LayoutButton | null,
  devices: readonly Device[],
): LayoutButton | null {
  const command = formCommand(form, devices);
  if (!command) return null;
  const next: LayoutButton = { ...button, deviceId: form.deviceId, command: command.name };
  for (const field of SLOT_FIELDS) delete next[field];
  Object.assign(next, commandSlot(command));
  // A fixed value (docs/API.md 12.4) is its command's only, the same one of a name on two
  // transports: another command would get a value that is not its own.
  const was = button && layoutButtonForm(button, devices, '');
  const same = was?.deviceId === form.deviceId && was.commandIndex === form.commandIndex;
  const device = devices.find((each) => each.id === form.deviceId);
  const spec = haValueSpec(device, command, devices);
  delete next.value;
  if (spec) Object.assign(next, formValue(spec, same ? button?.value : undefined, form.value));
  else if (same && button?.value !== undefined) next.value = button.value;
  const label = form.label.trim();
  if (label) next.label = label;
  else delete next.label;
  if (form.variant) next.variant = form.variant;
  else delete next.variant;
  if (form.holdRepeat === 'auto') delete next.holdRepeat;
  else next.holdRepeat = form.holdRepeat === 'on';
  return next;
}
