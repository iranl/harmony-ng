import type { CommandMatch } from '../devices/devices';
import { commandSlot } from '../../lib/services/devices';
import type { KeyRole } from './keys';
import {
  BLOCK_KEYS,
  FREE_ROLES,
  type BlockKey,
  type WebKey,
  type WebLayout,
  type WebSection,
} from './web-layout';

/**
 * The changes of the web remote's editor (docs/BUTTON_EDITING_DESIGN.md 2.3), on a layout as
 * `webLayout()` gives it. Pure functions: each returns the layout it makes.
 */

/** Something of a remote the editor selects. */
export type Place =
  { kind: 'block' } | { kind: 'key'; role: BlockKey } | { kind: 'section'; section: number } | Slot;

/** The three places below the arrows, as the section of their slots. */
export const BELOW = 'below';

/** A slot of the grid, or a place below the arrows; one past a section's keys is empty. */
export interface Slot {
  kind: 'slot';
  section: number | typeof BELOW;
  slot: number;
}

/** A place as one word: `slot-1-3`, `key-mute`. */
export const placeId = (place: Place | null): string => Object.values(place ?? {}).join('-');

/** The slot such a word names; null for any other place. */
export function slotOf(id: string | undefined): Slot | null {
  const [, section, slot] = /^slot-(\d+|below)-(\d+)$/.exec(id ?? '') ?? [];
  if (section === undefined) return null;
  return { kind: 'slot', section: sectionOf(section), slot: Number(slot) };
}

/** The section of a slot, from its text. */
export const sectionOf = (text: string): Slot['section'] => (text === BELOW ? BELOW : Number(text));

export const samePlace = (a: Place | null, b: Place | null): boolean => placeId(a) === placeId(b);

/** The slots of a row, on every window. */
export const ROW = 4;

/** The slots the editor shows for a section: whole rows, one at least. */
export const slotCount = (keys: readonly unknown[]): number =>
  Math.max(1, Math.ceil(keys.length / ROW)) * ROW;

/** What the slots of a section, or the places below the arrows, hold. */
const keysOf = ({ block, sections }: WebLayout, section: Slot['section']): WebSection['keys'] =>
  section === BELOW ? block.below : (sections[section]?.keys ?? []);

/** The last slot a key can move later to. */
export const lastSlot = (layout: WebLayout, section: Slot['section']): number => {
  const keys = keysOf(layout, section);
  return (section === BELOW ? keys.length : slotCount(keys)) - 1;
};

/** Whether a key can go below the arrows: a place is empty there, and shown. */
export const hasFreeBelow = ({ block }: WebLayout): boolean =>
  !block.hidden && block.below.includes(null);

/** The colours a button can be given, as stored (`BUTTON_VARIANTS` of the legacy editor). */
export const BUTTON_VARIANTS = ['', 'primary', 'accent', 'warning', 'danger'] as const;

/** The key stored at a place; null for an empty slot, or a place that has none. */
export function cellAt(layout: WebLayout, place: Place): WebKey | null {
  if (place.kind === 'key') return { ...layout.block.keys?.[place.role], key: place.role };
  if (place.kind === 'slot') return keysOf(layout, place.section)[place.slot] ?? null;
  return null;
}

/** Where the remote shows one of the app's keys; null when it does not, as with a hidden block. */
export function placeOf({ block, sections }: WebLayout, role: KeyRole): Place | null {
  const blockKey = BLOCK_KEYS.find((key) => key === role);
  if (blockKey && !block.hidden) return { kind: 'key', role: blockKey };
  const rows: [Slot['section'], WebSection['keys']][] = [
    [BELOW, block.hidden ? [] : block.below],
    ...sections.map(({ keys }, index): [number, WebSection['keys']] => [index, keys]),
  ];
  for (const [section, keys] of rows) {
    const slot = keys.findIndex((cell) => cell?.key === role);
    if (slot >= 0) return { kind: 'slot', section, slot };
  }
  return null;
}

const withSection = (
  layout: WebLayout,
  index: number,
  change: (section: WebSection) => WebSection,
) => ({
  ...layout,
  sections: layout.sections.map((each, at) => (at === index ? change(each) : each)),
});

/** Keys filled up to `length` with empty slots. */
const filled = (keys: WebSection['keys'], length: number): WebSection['keys'] =>
  Array.from({ length: Math.max(keys.length, length) }, (_, slot) => keys[slot] ?? null);

/** The layout with `cell` at a place; null empties the slot, or gives the block its default key. */
export function withCell(layout: WebLayout, place: Place, cell: WebKey | null): WebLayout {
  if (place.kind === 'key') {
    const keys = { ...layout.block.keys, [place.role]: { ...cell } };
    delete keys[place.role]?.key;
    if (!cell || !isChanged(cell)) delete keys[place.role];
    return { ...layout, block: { ...layout.block, keys } };
  }
  if (place.kind !== 'slot') return layout;
  if (place.section === BELOW) {
    const below = layout.block.below.with(place.slot, cell);
    return { ...layout, block: { ...layout.block, below } };
  }
  return withSection(layout, place.section, (section) => ({
    ...section,
    keys: filled(section.keys, place.slot + 1).with(place.slot, cell),
  }));
}

/** The layout with what two slots hold swapped: a key moves to an empty slot. */
export const swapped = (layout: WebLayout, from: Slot, to: Slot): WebLayout =>
  withCell(withCell(layout, from, cellAt(layout, to)), to, cellAt(layout, from));

/** The layout with a row of empty slots at the end of a section. */
export const withNewRow = (layout: WebLayout, index: number): WebLayout =>
  withSection(layout, index, (section) => ({
    ...section,
    keys: filled(section.keys, slotCount(section.keys) + ROW),
  }));

/** The layout as it is stored: without the empty slots at the end of its sections. */
export const trimmed = (layout: WebLayout): WebLayout => ({
  ...layout,
  sections: layout.sections.map((section) => ({
    ...section,
    keys: section.keys.slice(0, section.keys.findLastIndex(Boolean) + 1),
  })),
});

/** The first empty slot of a section, in a new row when it is full. */
export function freeSlot(layout: WebLayout, section: Slot['section']): Slot {
  const keys = keysOf(layout, section);
  const empty = keys.indexOf(null);
  return { kind: 'slot', section, slot: empty < 0 ? keys.length : empty };
}

export const withHiddenBlock = (layout: WebLayout, hidden: boolean): WebLayout => ({
  ...layout,
  block: { ...layout.block, hidden },
});

export const withNewSection = (layout: WebLayout): WebLayout => ({
  ...layout,
  sections: [...layout.sections, { keys: [] }],
});

export const withoutSection = (layout: WebLayout, index: number): WebLayout => ({
  ...layout,
  sections: layout.sections.filter((_, at) => at !== index),
});

/** An empty title is none, also for a section of the app's. */
export const withTitle = (layout: WebLayout, index: number, title: string): WebLayout =>
  withSection(layout, index, (section) => ({ ...section, title }));

export function withMovedSection(layout: WebLayout, index: number, by: -1 | 1): WebLayout {
  const sections = [...layout.sections];
  const [moved] = sections.splice(index, 1);
  if (moved) sections.splice(index + by, 0, moved);
  return { ...layout, sections };
}

/** What a button sends, apart from its look: what a new command replaces. */
const COMMAND_FIELDS = [
  'deviceId',
  'command',
  'commandId',
  'transport',
  'plugin',
  'value',
] as const;

/** A key without a command of its own: the app's key of its role is then the default one. */
export function withoutCommand(cell: WebKey): WebKey {
  const next = { ...cell };
  for (const field of COMMAND_FIELDS) delete next[field];
  return next;
}

/** A key that sends the command picked; its fixed value was the other command's. */
export const withCommand = (
  cell: WebKey | null,
  { device, command }: Pick<CommandMatch, 'device' | 'command'>,
): WebKey => ({
  ...withoutCommand(cell ?? {}),
  deviceId: device.id,
  command: command.name,
  ...commandSlot(command),
});

/** A key with some fields changed; an undefined one is left out. */
export function withFields(cell: WebKey, fields: Partial<WebKey>): WebKey {
  const next = { ...cell, ...fields };
  for (const [name, value] of Object.entries(next)) if (value === undefined) delete next[name];
  return next;
}

/** Whether a key of the app's was changed: a command, a name, a colour or a hold of its own. */
export const isChanged = (cell: WebKey): boolean =>
  Object.keys(cell).some((name) => name !== 'key');

/** The app's keys that no slot shows, with those of a hidden block. */
export function unplacedRoles({ block, sections }: WebLayout): KeyRole[] {
  const cells = [...(block.hidden ? [] : block.below), ...sections.flatMap(({ keys }) => keys)];
  const placed = new Set(cells.map((cell) => cell?.key));
  return [...(block.hidden ? BLOCK_KEYS : []), ...FREE_ROLES].filter((role) => !placed.has(role));
}
