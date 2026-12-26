import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import {
  webLayoutKey,
  type LayoutButton,
  type RemoteLayout,
  type RemoteLayouts,
} from '../../lib/services/remote-layouts';
import type { Device } from '../../lib/services/types';
import { haValueSpec, nameWithStep } from '../devices/ha-value';
import { isRecord } from '../../lib/util/guards';
import {
  bindingRepeats,
  isKeyRole,
  isRoleCommand,
  KEY_COLOURS,
  roleKey,
  type KeyBindings,
  type KeyRole,
  type RemoteKey,
} from './keys';
import {
  EDITABLE_KEYS,
  KEYPAD_KEY,
  sameCommand,
  savedButtons,
  savedKey,
  savedKeypadKeys,
  tintOf,
} from './layout';
import { legacyCaption } from './legacy-layout';

/**
 * The web remote's own layout (docs/BUTTON_EDITING_DESIGN.md 2.1 and 4.3, docs/API.md 7.6): the
 * block of volume and arrows with three places below it, then sections of four slots a row. It has
 * its own record beside the legacy one, which this app reads for a remote that has none yet, and
 * never writes.
 */

/** The keys of the block, which keep their place. */
export const BLOCK_KEYS = [
  'up',
  'left',
  'select',
  'right',
  'down',
  'volumeDown',
  'mute',
  'volumeUp',
] as const satisfies readonly KeyRole[];
export type BlockKey = (typeof BLOCK_KEYS)[number];

/** The keys of the three places below the arrows, by default. */
const BELOW_KEYS = ['home', 'back', 'exit'] as const satisfies readonly KeyRole[];

/** A key as stored: one of the app's (`key`), a button of the user's, or the first sending a command given to it. */
export type WebKey = Partial<LayoutButton> & { key?: string };

/** The sections the app makes, whose titles follow the language, in their order. */
const PRESETS = {
  playback: [
    'remote.playback_page',
    ['rewind', 'play', 'pause', 'fastForward', 'stop', 'record', 'replay', 'skip'],
  ],
  navigation: [
    'remote.navigation_page',
    ['menu', 'channelUp', 'channelDown', 'pageUp', 'pageDown'],
  ],
  other: ['remote.other_keys', ['guide', 'info', 'dvr']],
  colours: ['remote.colour_keys', KEY_COLOURS],
  buttons: [
    'remote.on_screen_buttons',
    ['input', 'audio', 'options', 'subtitles', 'previousChannel'],
  ],
} as const satisfies Record<string, readonly [MessageKey, readonly KeyRole[]]>;
type Preset = keyof typeof PRESETS;

/** The app's keys outside the block, in the order of the default. */
export const FREE_ROLES: readonly KeyRole[] = [
  ...BELOW_KEYS,
  ...Object.values(PRESETS).flatMap(([, roles]) => roles),
];

export interface WebSection {
  preset?: string;
  title?: string;
  /** Four slots a row; an empty one is null. */
  keys: (WebKey | null)[];
}

/** A layout as stored; the fields this app does not know go back as they were. */
export interface WebLayout {
  block: {
    hidden?: boolean;
    keys?: Partial<Record<BlockKey, WebKey>>;
    /** The three places below the arrows; an empty one is null. */
    below: (WebKey | null)[];
  };
  sections: WebSection[];
}

/** What a remote's layout is made from. */
export interface LayoutSource {
  /** What the app's keys send without a command of their own. */
  readonly bindings: KeyBindings;
  /** The devices a saved button may send to. */
  readonly devices: readonly Device[];
  /** For a legacy layout that is the whole remote: a key a default put there (legacyKeypadCell()). */
  readonly keypadCell?: (button: LayoutButton, slot: number) => boolean;
}

/**
 * The layout of the remote `key` (`layoutKey`): its record, whose missing parts are the default's.
 * A remote without a record starts from its legacy layout, in the new arrangement at once: this is
 * the one place that decides what an update shows (BUTTON_EDITING_DESIGN 4.3, option A). An empty
 * record is the default, whatever the legacy layout says.
 */
export function webLayout(
  layouts: RemoteLayouts['layouts'],
  key: string,
  source: LayoutSource,
): WebLayout {
  const record: unknown = layouts?.[webLayoutKey(key)];
  if (!isRecord(record)) return madeLayout(source, layouts?.[key]);
  const block = isRecord(record.block) ? record.block : {};
  // Sections saved before there were places below the arrows have all the keys the user kept.
  const { block: usual, sections }: WebLayout = Array.isArray(record.sections)
    ? {
        block: { below: [] },
        sections: record.sections
          .filter(isRecord)
          .map((section) => ({ ...section, keys: cells(section.keys) })),
      }
    : madeLayout(source);
  const below = Array.isArray(block.below) ? cells(block.below) : usual.below;
  return { ...record, block: { ...block, below: placesBelow(below, sections) }, sections };
}

/** Stored keys; what is none is an empty slot. */
const cells = (keys: unknown): (WebKey | null)[] =>
  Array.isArray(keys) ? keys.map((cell: unknown) => (isRecord(cell) ? cell : null)) : [];

/**
 * The three places, without the app's keys that a section has: an app that does not know the places,
 * or an edit with the block hidden, put them there last.
 */
function placesBelow(below: WebLayout['block']['below'], sections: readonly WebSection[]) {
  const inSections = new Set(sections.flatMap(({ keys }) => keys.map((cell) => cell?.key)));
  return BELOW_KEYS.map((_, slot) => {
    const cell = below[slot] ?? null;
    return isKeyRole(cell?.key) && inSections.has(cell.key) ? null : cell;
  });
}

/**
 * The layout made for the user: Home, Back and Exit below the arrows, and the other keys the
 * devices have a command for in the app's sections.
 * From a legacy layout, a key it changed keeps its command, name and colour, and its on-screen
 * buttons take the place of the default ones, and of an unchanged key that sends the same.
 */
function madeLayout(
  { bindings, devices, keypadCell }: LayoutSource,
  legacy?: RemoteLayout,
): WebLayout {
  const grid = legacy?.grid ?? [];
  const changed = keypadCell ? savedKeypadKeys(grid, devices, keypadCell) : {};
  const keys: KeyBindings = { ...bindings, ...changed };
  const buttons = savedButtons(grid, devices, keys, keypadCell);
  const sent = buttons.flatMap((button) => savedKey(button, devices)?.binding ?? []);
  const cell = (role: KeyRole): WebKey =>
    changed[role] ? changedKey(role, grid[EDITABLE_KEYS.get(role)!]!) : { key: role };
  /** Whether a button of the user's takes the place of a key. */
  const replaced = (role: KeyRole): boolean => {
    const binding = keys[role];
    return !changed[role] && !!binding && sent.some((other) => sameCommand(other, binding));
  };

  const sections = Object.entries(PRESETS).map(([preset, [, roles]]) => ({
    preset,
    keys:
      preset === 'buttons' && buttons.length > 0
        ? buttons
        : roles.filter((role) => keys[role] && !replaced(role)).map(cell),
  }));
  return {
    block: {
      keys: Object.fromEntries(
        BLOCK_KEYS.filter((role) => changed[role]).map((role) => [role, cell(role)]),
      ),
      below: BELOW_KEYS.map((role) => (replaced(role) ? null : cell(role))),
    },
    sections: sections.filter((section) => section.keys.length > 0),
  };
}

/** A key changed in its legacy slot, without the caption and the style that slot has by default. */
function changedKey(role: KeyRole, button: LayoutButton): WebKey {
  const key: WebKey = { ...button, key: role };
  const usual = legacyCaption(EDITABLE_KEYS.get(role)!);
  delete key[KEYPAD_KEY];
  if (key.label === usual?.label) delete key.label;
  if (key.variant === usual?.variant) delete key.variant;
  return key;
}

/** A section as it shows: its title, if any, and its keys, an empty slot as null. */
export interface ShownSection {
  title: string | null;
  keys: (RemoteKey | null)[];
}

/** A layout as the remote shows it. */
export interface WebRemote {
  /** Null when hidden. */
  block: Record<BlockKey, RemoteKey> | null;
  /** The three places below the arrows; none with the block hidden. */
  below: (RemoteKey | null)[];
  sections: ShownSection[];
  /** The key a keyboard key presses: the one shown for the role, else the app's own. */
  key: (role: KeyRole) => RemoteKey | null;
}

/** The keys of a layout with what each sends now. */
export function webRemote(
  layout: WebLayout,
  { bindings, devices }: Pick<LayoutSource, 'bindings' | 'devices'>,
): WebRemote {
  const block = layout.block.hidden
    ? null
    : (Object.fromEntries(
        BLOCK_KEYS.map((role) => {
          const own = layout.block.keys?.[role];
          // The block has no colours.
          const key = { ...(isRecord(own) && own), key: role, variant: undefined };
          return [role, webKey(key, bindings, devices)];
        }),
      ) as Record<BlockKey, RemoteKey>);
  const shown = (keys: readonly (WebKey | null)[]) =>
    keys.map((cell) => cell && webKey(cell, bindings, devices));
  const below = block ? shown(layout.block.below) : [];
  const sections = layout.sections.map((section) => ({
    title: sectionTitle(section),
    keys: shown(section.keys),
  }));
  const placed = [...Object.values(block ?? {}), ...below, ...sections.flatMap(({ keys }) => keys)];
  return {
    block,
    below,
    sections,
    key: (role) =>
      placed.find((key) => key?.role === role) ??
      ((BLOCK_KEYS as readonly KeyRole[]).includes(role) ? null : roleKey(role, bindings)),
  };
}

/** A section's title: the user's, else its preset's; null for none. */
export function sectionTitle({ title, preset }: WebSection): string | null {
  if (typeof title === 'string') return title.trim() || null;
  return preset !== undefined && Object.hasOwn(PRESETS, preset)
    ? t(PRESETS[preset as Preset][0])
    : null;
}

/**
 * A stored key as it counts now. The name, the colour and the hold given to a key of the app's
 * with a command were for that command: once its device or it is gone, the key is the plain one.
 */
export const currentCell = (cell: WebKey, devices: readonly Device[]): WebKey =>
  isKeyRole(cell.key) &&
  typeof cell.command === 'string' &&
  !savedKey(cell as LayoutButton, devices)
    ? { key: cell.key }
    : cell;

/**
 * A stored key, with what it sends: its own command, else what the app's key of that role sends.
 * A button whose device or command is gone sends nothing, as one this app does not know.
 */
function webKey(stored: WebKey, bindings: KeyBindings, devices: readonly Device[]): RemoteKey {
  const cell = currentCell(stored, devices);
  const own = typeof cell.command === 'string' ? savedKey(cell as LayoutButton, devices) : null;
  if (!isKeyRole(cell.key)) {
    const label = String(cell.label || cell.command || cell.key || '?');
    return own ?? { label, binding: null, repeats: false };
  }
  const role = cell.key;
  const key = roleKey(role, bindings);
  const binding = own?.binding ?? key.binding;
  const command = own?.binding?.command;
  const caption =
    (typeof cell.label === 'string' && cell.label.trim()) ||
    (command && !isRoleCommand(role, command.name)
      ? nameWithStep(
          command.name,
          haValueSpec(own?.binding?.device, command, devices),
          own?.binding?.by,
        )
      : undefined);
  return {
    role,
    label: caption ?? key.label,
    captioned: caption !== undefined,
    binding,
    repeats: cell.holdRepeat ?? (binding !== null && bindingRepeats(binding, undefined, devices)),
    // The four colour keys keep theirs.
    tint: (KEY_COLOURS as readonly KeyRole[]).includes(role) ? undefined : tintOf(cell.variant),
  };
}

/** Keys as the running remote shows them: one that sends nothing is an empty slot. */
export const usableKeys = (keys: readonly (RemoteKey | null)[]): (RemoteKey | null)[] =>
  keys.map((key) => (key?.binding ? key : null));

/**
 * The sections as the running remote shows them: their keys stay where they are; a section with none
 * left is not shown.
 */
export function usableSections(sections: readonly ShownSection[]): ShownSection[] {
  return sections.flatMap(({ title, keys }) => {
    const usable = usableKeys(keys);
    const last = usable.findLastIndex(Boolean);
    return last < 0 ? [] : [{ title, keys: usable.slice(0, last + 1) }];
  });
}
