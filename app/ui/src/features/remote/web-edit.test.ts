import { describe, expect, it } from 'vitest';
import { lamp, tv } from '../../test/fixtures/remote';
import {
  BELOW,
  cellAt,
  freeSlot,
  hasFreeBelow,
  isChanged,
  lastSlot,
  placeId,
  slotCount,
  slotOf,
  swapped,
  trimmed,
  unplacedRoles,
  withCell,
  withCommand,
  withFields,
  withHiddenBlock,
  withMovedSection,
  withNewRow,
  withNewSection,
  withoutSection,
  type Slot,
} from './web-edit';
import type { WebKey, WebLayout } from './web-layout';

const at = (section: Slot['section'], slot: number): Slot => ({ kind: 'slot', section, slot });
const layout: WebLayout = {
  block: { keys: { mute: { label: 'Quiet' } }, below: [{ key: 'home' }, null, { key: 'exit' }] },
  sections: [
    { preset: 'playback', keys: [{ key: 'play' }, null, { key: 'stop' }] },
    { title: 'Mine', keys: [{ key: 'red' }, { key: 'green' }, { key: 'yellow' }, { key: 'blue' }] },
  ],
};
const row = (keys: (WebKey | null)[]) => keys.map((cell) => cell?.key ?? '-').join(' ');
/** The keys of each section by role, an empty slot as `-`. */
const rows = ({ sections }: WebLayout) => sections.map(({ keys }) => row(keys));
const places = ({ block }: WebLayout) => row(block.below);

describe('the changes of the web remote’s editor', () => {
  it('moves a key to an empty slot, past the last one too, and swaps two keys', () => {
    expect(rows(swapped(layout, at(0, 0), at(0, 1)))[0]).toBe('- play stop');
    expect(rows(swapped(layout, at(0, 0), at(0, 2)))[0]).toBe('stop - play');
    expect(rows(swapped(layout, at(0, 0), at(1, 5)))).toEqual([
      '- - stop',
      'red green yellow blue - play',
    ]);
    expect(rows(layout)).toEqual(['play - stop', 'red green yellow blue']);
  });

  it('moves and swaps keys between the grid and the places below the arrows', () => {
    const moved = swapped(layout, at(0, 0), at(BELOW, 1));
    expect([places(moved), rows(moved)[0]]).toEqual(['home play exit', '- - stop']);
    const traded = swapped(layout, at(BELOW, 0), at(1, 1));
    expect([places(traded), rows(traded)[1]]).toEqual(['green - exit', 'red home yellow blue']);
    expect(places(swapped(layout, at(BELOW, 0), at(BELOW, 1)))).toBe('- home exit');
    expect(places(withCell(layout, at(BELOW, 0), null))).toBe('- - exit');
    expect(places(layout)).toBe('home - exit');
  });

  it('offers the places below the arrows while one is empty and shown', () => {
    expect(freeSlot(layout, BELOW)).toEqual(at(BELOW, 1));
    expect(lastSlot(layout, BELOW)).toBe(2);
    expect(lastSlot(layout, 0)).toBe(3);
    expect(hasFreeBelow(layout)).toBe(true);
    expect(hasFreeBelow(withHiddenBlock(layout, true))).toBe(false);
    expect(hasFreeBelow(withCell(layout, at(BELOW, 1), { key: 'back' }))).toBe(false);
  });

  it('finds a free slot, in a new row of a full section', () => {
    expect(freeSlot(layout, 0)).toEqual(at(0, 1));
    expect(freeSlot(layout, 1)).toEqual(at(1, 4));
    expect(slotCount([])).toBe(4);
    expect(slotCount(withNewRow(layout, 1).sections[1]!.keys)).toBe(8);
  });

  it('stores no empty slots at the end of a section, and keeps the empty sections', () => {
    const grown = withNewSection(withNewRow(withCell(layout, at(0, 2), null), 1));
    expect(rows(trimmed(grown))).toEqual(['play', 'red green yellow blue', '']);
  });

  it('moves and removes a section with its keys', () => {
    expect(rows(withMovedSection(layout, 0, 1))).toEqual(['red green yellow blue', 'play - stop']);
    expect(rows(withoutSection(layout, 0))).toEqual(['red green yellow blue']);
  });

  it('gives a key of the block its command, its name, and its default back', () => {
    const mute = { kind: 'key', role: 'mute' } as const;
    expect(cellAt(layout, mute)).toEqual({ key: 'mute', label: 'Quiet' });
    expect(withCell(layout, mute, { key: 'mute' }).block.keys).toEqual({});
    expect(withCell(layout, mute, { key: 'mute', command: 'Mute' }).block.keys).toEqual({
      mute: { command: 'Mute' },
    });
  });

  it('changes a command without its value, and keeps the look and unknown fields', () => {
    const cell = { label: 'Lamp', variant: 'accent', deviceId: tv.id, command: 'Dim', value: 0.5 };
    const own = { ...cell, by: -5, later: true } as WebKey;
    const command = { device: lamp, command: { name: 'Toggle', id: 7 }, slot: 0 };

    expect(withCommand(own, command as never)).toEqual({
      label: 'Lamp',
      variant: 'accent',
      later: true,
      deviceId: lamp.id,
      command: 'Toggle',
      commandId: '7',
    });
    expect(withFields(own, { label: undefined })).not.toHaveProperty('label');
    expect([isChanged({ key: 'play' }), isChanged({ key: 'play', label: 'Go' })]).toEqual([
      false,
      true,
    ]);
  });

  it('offers the app’s keys that have no slot, with those of a hidden block', () => {
    expect(unplacedRoles(layout)).not.toContain('play');
    expect(unplacedRoles(layout)).toContain('pause');
    expect(unplacedRoles(layout)).not.toContain('mute');
    expect(unplacedRoles(layout)).toContain('back');
    expect(unplacedRoles(layout)).not.toContain('home');
    expect(unplacedRoles(withHiddenBlock(layout, true))).toEqual(
      expect.arrayContaining(['mute', 'home', 'back', 'exit']),
    );
  });

  it('names each place', () => {
    expect([placeId(at(1, 3)), placeId({ kind: 'key', role: 'mute' }), placeId(null)]).toEqual([
      'slot-1-3',
      'key-mute',
      '',
    ]);
    expect(placeId(at(BELOW, 2))).toBe('slot-below-2');
    expect(slotOf('slot-below-2')).toEqual(at(BELOW, 2));
    expect([slotOf('slot-1-13'), slotOf('key-mute'), slotOf(undefined)]).toEqual([
      at(1, 13),
      null,
      null,
    ]);
  });
});
