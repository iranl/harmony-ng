import { describe, expect, it } from 'vitest';
import type { LayoutButton } from '../../lib/services/remote-layouts';
import type { Device } from '../../lib/services/types';
import { lamp, receiver, remoteDevicesFixture, tv } from '../../test/fixtures/remote';
import { bindKeys } from './keys';
import { defaultOnScreenKeys, EDITABLE_KEYS, KEYPAD_KEY, onScreenSlots } from './layout';
import { legacyDefaultGrid } from './legacy-layout';
import {
  asKey,
  defaultGrid,
  editableGrid,
  GRID_SLOTS,
  keyCell,
  layoutButtonForm,
  legacyKeypadCell,
  layoutButtonFromForm,
  moved,
  withButton,
  withKey,
  withoutButton,
  type Grid,
} from './layout-edit';

const devices = remoteDevicesFixture;
const tvPower: LayoutButton = { deviceId: tv.id, command: 'PowerToggle', label: 'TV power' };
const mute: LayoutButton = { deviceId: receiver.id, command: 'Mute' };
const toggle: LayoutButton = { deviceId: lamp.id, command: 'Toggle', label: 'Lamp' };
const defaults: Grid = [mute, ...Array<null>(GRID_SLOTS - 1).fill(null)];
const fallback = { grid: () => defaults.slice() };

/** A grid of 40 with these buttons first. */
const gridOf = (...buttons: (LayoutButton | null)[]): Grid => [
  ...buttons,
  ...Array<null>(GRID_SLOTS - buttons.length).fill(null),
];

/** A device with one name on two transports, as a combined device has (docs/API.md 3.10). */
const combined: Device = {
  id: '3009',
  name: 'Projector',
  type: 'IR',
  commands: [
    { id: 'a1', name: 'PowerOn', transport: 'ir' },
    { id: 'b2', name: 'PowerOn', transport: 'http', plugin: 'epson' },
  ],
};

describe('editableGrid', () => {
  it('starts from the default when nothing is saved, nothing usable, or the old default', () => {
    for (const stored of [undefined, 'not a grid', [], [null, { label: 'no command' }]]) {
      expect(editableGrid(stored, devices, fallback)).toEqual({ grid: defaults, dropped: 0 });
    }
    const old = gridOf(tvPower);
    expect(
      editableGrid(old, devices, { ...fallback, isDefault: (grid) => grid[0] === old[0] }),
    ).toEqual({ grid: defaults, dropped: 0 });
  });

  it('clears the buttons whose device or command is gone, and keeps 40 slots', () => {
    const stored = [
      tvPower,
      { deviceId: '9999', command: 'Power' },
      null,
      { deviceId: receiver.id, command: 'Sleep' },
      toggle,
    ];

    expect(editableGrid(stored, devices, fallback)).toEqual({
      grid: gridOf(tvPower, null, null, null, toggle),
      dropped: 2,
    });
    // A longer grid, from a hand-edited file, is cut to what the legacy remote reads.
    expect(editableGrid([...gridOf(tvPower), toggle], devices, fallback).grid).toHaveLength(40);
  });

  it('goes back to the default when no button is left', () => {
    expect(editableGrid([{ deviceId: '9999', command: 'Power' }], devices, fallback)).toEqual({
      grid: defaults,
      dropped: 1,
    });
  });
});

describe('grid edits', () => {
  it('puts a button in its slot, or in the first free one, and none in a full grid', () => {
    const grid = gridOf(tvPower, null, mute);

    expect(withButton(grid, null, toggle)?.slice(0, 3)).toEqual([tvPower, toggle, mute]);
    expect(withButton(grid, 2, toggle)?.slice(0, 3)).toEqual([tvPower, null, toggle]);
    expect(withButton(Array<LayoutButton>(GRID_SLOTS).fill(mute), null, toggle)).toBeNull();
    expect(withoutButton(grid, 0).slice(0, 3)).toEqual([null, null, mute]);
  });

  it('puts a new button in a slot that is no key’s before one that is', () => {
    // Slot 0 is Power's, which is a button; the next free slots before 9 are keys' but Input's.
    const grid = gridOf(tvPower, mute);
    const keySlots = new Set(EDITABLE_KEYS.values());

    const next = withButton(grid, null, toggle)!;
    const at = next.indexOf(toggle);
    expect(keySlots.has(at)).toBe(false);
    expect(at).toBe(9);
    // Only keys' slots left: a button takes the first.
    const keysOnly = grid.map((cell, slot) => (keySlots.has(slot) ? null : (cell ?? mute)));
    expect(withButton(keysOnly, null, toggle)!.indexOf(toggle)).toBe(Math.min(...keySlots));
  });

  it('puts a key in its slot, moving a button there to a free slot first', () => {
    const slot = EDITABLE_KEYS.get('dvr')!;
    const key = asKey(mute, 'dvr');
    const grid = withButton(gridOf(), slot, toggle)!;

    const kept = withKey(grid, slot, key, true)!;
    expect(kept[slot]).toEqual({ ...mute, [KEYPAD_KEY]: 'dvr' });
    // Power's slot is a button's.
    expect(kept.indexOf(toggle)).toBe(0);
    expect(withKey(grid, slot, null, false)!.includes(toggle)).toBe(false);
    // No free slot for the button: nothing changes.
    expect(withKey(Array<LayoutButton>(GRID_SLOTS).fill(toggle), slot, key, true)).toBeNull();
    expect(withKey(Array<LayoutButton>(GRID_SLOTS).fill(toggle), slot, key, false)![slot]).toBe(
      key,
    );
  });

  it('opens a key on its saved cell, else on what it sends in the legacy style, without the caption', () => {
    const slot = EDITABLE_KEYS.get('volumeUp')!;
    const saved = asKey(toggle, 'volumeUp');
    const command = { id: 'v1', name: 'VolumeUp', transport: 'ir' };

    expect(keyCell(slot, saved, undefined, tv.id)).toBe(saved);
    // The slot's legacy caption is no label of the admin's: the field starts empty.
    const captioned = { ...mute, label: 'VOL +', variant: 'warning', [KEYPAD_KEY]: 'volumeUp' };
    expect(keyCell(slot, captioned, undefined, tv.id)).toEqual({
      ...mute,
      variant: 'warning',
      [KEYPAD_KEY]: 'volumeUp',
    });
    expect(captioned.label).toBe('VOL +');
    expect(keyCell(slot, null, { device: receiver, command }, tv.id)).toEqual({
      deviceId: receiver.id,
      command: 'VolumeUp',
      commandId: 'v1',
      transport: 'ir',
      variant: '',
    });
    expect(keyCell(EDITABLE_KEYS.get('mute')!, null, undefined, tv.id)).toEqual({
      deviceId: tv.id,
      command: '',
      variant: 'warning',
    });
  });

  it('saves a key with its label, else the legacy caption for one of its own commands only', () => {
    const volumeUp = { deviceId: receiver.id, command: 'VolumeUp' };

    expect(asKey({ ...toggle, label: 'Lights' }, 'volumeUp')).toEqual({
      ...toggle,
      label: 'Lights',
      [KEYPAD_KEY]: 'volumeUp',
    });
    expect(asKey(volumeUp, 'volumeUp')).toEqual({
      ...volumeUp,
      label: 'VOL +',
      [KEYPAD_KEY]: 'volumeUp',
    });
    // Another command: no caption, so the legacy remote shows the command's name.
    expect(asKey({ deviceId: lamp.id, command: 'Toggle' }, 'volumeUp')).toEqual({
      deviceId: lamp.id,
      command: 'Toggle',
      [KEYPAD_KEY]: 'volumeUp',
    });
  });

  it('swaps a button with the next one shown, leaving the keys between in their slots', () => {
    // Slot 1 holds a keypad key: it is not shown, and stays.
    const grid = gridOf(tvPower, mute, toggle);
    const shown = [0, 2];

    expect(moved(grid, shown, 0, 1).slice(0, 3)).toEqual([toggle, mute, tvPower]);
    expect(moved(grid, shown, 1, -1).slice(0, 3)).toEqual([toggle, mute, tvPower]);
    expect(moved(grid, shown, 1, 1)).toBe(grid);
  });
});

describe('the button form', () => {
  it('reads a stored button, its command found as the legacy remote finds it', () => {
    expect(
      layoutButtonForm(
        {
          deviceId: receiver.id,
          command: 'MUTE',
          label: 'Quiet',
          variant: 'danger',
          holdRepeat: false,
        },
        devices,
        '',
      ),
    ).toEqual({
      deviceId: receiver.id,
      commandIndex: '3',
      value: '',
      label: 'Quiet',
      variant: 'danger',
      holdRepeat: 'off',
    });
    // An unknown style reads as dark; a command gone names none.
    expect(
      layoutButtonForm({ ...mute, variant: 'pink', holdRepeat: true }, devices, ''),
    ).toMatchObject({
      variant: '',
      holdRepeat: 'on',
    });
    expect(
      layoutButtonForm({ deviceId: receiver.id, command: 'Sleep' }, devices, '').commandIndex,
    ).toBe('');
  });

  it('starts a new button on the first command of the device given', () => {
    expect(layoutButtonForm(null, devices, tv.id)).toEqual({
      deviceId: tv.id,
      commandIndex: '0',
      value: '',
      label: '',
      variant: '',
      holdRepeat: 'auto',
    });
  });

  it('writes the command with its reference, and leaves out what the legacy remote defaults', () => {
    const stored = { ...mute, label: 'Old', variant: 'danger', holdRepeat: true, kept: 1 };
    const form = { ...layoutButtonForm(stored, devices, ''), label: ' ', variant: '' as const };

    expect(layoutButtonFromForm({ ...form, holdRepeat: 'auto' }, stored, devices)).toEqual({
      deviceId: receiver.id,
      command: 'Mute',
      kept: 1,
    });
    expect(
      layoutButtonFromForm(
        { ...form, label: 'Quiet', variant: 'accent', holdRepeat: 'off' },
        stored,
        devices,
      ),
    ).toEqual({ ...mute, label: 'Quiet', variant: 'accent', holdRepeat: false, kept: 1 });
  });

  it('keeps a fixed value with its own command only', () => {
    const sliders: Device = {
      id: '23',
      name: 'Lounge',
      type: 'HomeAssistant',
      commands: [{ name: 'Brightness' }, { name: 'Volume' }],
    };
    const all = [...devices, sliders];
    const stored: LayoutButton = { deviceId: '23', command: 'Brightness', value: 0.4 };
    const form = layoutButtonForm(stored, all, '');

    expect(layoutButtonFromForm({ ...form, label: 'Dim' }, stored, all)).toMatchObject({
      value: 0.4,
    });
    expect(layoutButtonFromForm({ ...form, commandIndex: '1' }, stored, all)).not.toHaveProperty(
      'value',
    );
    expect(
      layoutButtonFromForm({ ...form, deviceId: lamp.id, commandIndex: '0' }, stored, all),
    ).not.toHaveProperty('value');
  });

  it('sets the value of a Home Assistant slider or select from the value field', () => {
    const lounge: Device = {
      id: '23',
      name: 'Lounge',
      type: 'HomeAssistant',
      commands: [
        { name: 'Brightness', kind: 'slider', ha: { key: 'brightness' } },
        { name: 'Input', kind: 'select', options: ['TV', 'HDMI 2'], ha: { key: 'input' } },
        { name: 'Volume', kind: 'slider', ha: { key: 'volume' } },
      ],
    };
    const all = [...devices, lounge];
    const stored: LayoutButton = { deviceId: '23', command: 'Brightness', value: 0.3333 };
    const form = layoutButtonForm(stored, all, '');
    expect(form.value).toBe('33.3');

    // Shown as stored: the value is not rounded by an edit of something else.
    expect(layoutButtonFromForm({ ...form, label: 'Dim' }, stored, all)?.value).toBe(0.3333);
    expect(layoutButtonFromForm({ ...form, value: '60' }, stored, all)?.value).toBe(0.6);
    // Out of range or emptied: saved without a value, as the field says.
    expect(layoutButtonFromForm({ ...form, value: '140' }, stored, all)).not.toHaveProperty(
      'value',
    );
    expect(layoutButtonFromForm({ ...form, value: '' }, stored, all)).not.toHaveProperty('value');
    // Another command takes the field's value, never the old command's.
    expect(
      layoutButtonFromForm({ ...form, commandIndex: '1', value: 'HDMI 2' }, stored, all),
    ).toMatchObject({ command: 'Input', value: 'HDMI 2' });
    expect(
      layoutButtonFromForm({ ...form, commandIndex: '1', value: '' }, stored, all),
    ).not.toHaveProperty('value');
    // Another slider with the same text: the field's value, not the old command's stored one.
    expect(layoutButtonFromForm({ ...form, commandIndex: '2' }, stored, all)).toMatchObject({
      command: 'Volume',
      value: 0.333,
    });
    // A command that takes no value keeps one stored for it, and only for it.
    const plain: LayoutButton = { deviceId: tv.id, command: 'PowerToggle', value: 5 };
    const plainForm = layoutButtonForm(plain, all, '');
    expect(layoutButtonFromForm({ ...plainForm, label: 'TV' }, plain, all)?.value).toBe(5);
    const other = String(Number(plainForm.commandIndex) === 0 ? 1 : 0);
    expect(
      layoutButtonFromForm({ ...plainForm, commandIndex: other }, plain, all),
    ).not.toHaveProperty('value');
  });

  it('picks one of a name on two transports, and drops the other one’s reference', () => {
    const all = [...devices, combined];
    const stored = { deviceId: combined.id, command: 'PowerOn', commandId: 'a1', transport: 'ir' };
    const form = layoutButtonForm(stored, all, '');
    expect(form.commandIndex).toBe('0');

    expect(layoutButtonFromForm({ ...form, commandIndex: '1' }, stored, all)).toEqual({
      deviceId: combined.id,
      command: 'PowerOn',
      commandId: 'b2',
      transport: 'http',
      plugin: 'epson',
    });
  });

  it('builds nothing without a command', () => {
    const empty: Device = { id: '9', name: 'Empty', type: 'IR', commands: [] };
    const form = layoutButtonForm(null, [empty], '9');

    expect(form.commandIndex).toBe('');
    expect(layoutButtonFromForm(form, null, [empty])).toBeNull();
  });
});

describe('the default layout', () => {
  const scope = [receiver, tv];
  const bindings = bindKeys(scope);
  const legacy = legacyDefaultGrid(scope);
  const keypadCell = legacyKeypadCell(scope, devices);
  const slotOf = (caption: string) => legacy.findIndex((cell) => cell?.label === caption);

  it('tells the legacy default’s keypad keys by their slot, unchanged', () => {
    const power = slotOf('PWR');
    expect(keypadCell(legacy[power]!, power)).toBe(true);
    // Moved, or with another caption, it is the user's button.
    expect(keypadCell(legacy[power]!, power + 1)).toBe(false);
    expect(keypadCell({ ...legacy[power]!, label: 'TV' }, power)).toBe(false);
    // The legacy default's on-screen buttons are listed, as More keys shows them.
    const input = slotOf('INPUT');
    expect(input).toBeGreaterThanOrEqual(0);
    expect(keypadCell(legacy[input]!, input)).toBe(false);
  });

  it('lists the buttons More keys shows without a saved layout, and keeps the legacy keys', () => {
    const grid = defaultGrid(scope, bindings);
    const listed = onScreenSlots(grid, devices, bindings, { keypadCell }).map(
      (slot) => grid[slot]!.label,
    );

    expect(listed).toEqual(defaultOnScreenKeys(bindings).map((key) => key.label));
    expect(grid[slotOf('PWR')]).toEqual(legacy[slotOf('PWR')]);
    expect(grid).toHaveLength(GRID_SLOTS);
  });
});
