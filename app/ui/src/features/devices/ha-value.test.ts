import { describe, expect, it } from 'vitest';
import { commandOf } from '../../lib/services/devices';
import type { Device } from '../../lib/services/types';
import {
  bindingValueSpec,
  formValue,
  haValueSpec,
  valueFromText,
  valueProblem,
  valueText,
  type HaValueSpec,
} from './ha-value';

const lounge: Device = {
  id: '21',
  name: 'Lounge',
  type: 'HomeAssistant',
  commands: [
    { name: 'Toggle', kind: 'switch', ha: { key: 'toggle' } },
    { name: 'Brightness', kind: 'slider', ha: { key: 'brightness' } },
    { name: 'Input', kind: 'select', options: ['TV', 'HDMI 2'], ha: { key: 'input' } },
    { name: 'Scene', ha: { key: 'scene' } },
    { name: 'Odd', kind: 'select', options: [], ha: { key: 'odd' } },
    { name: 'Dial', kind: 'dial', ha: { key: 'dial' } },
    {
      name: 'Mode',
      kind: 'select',
      options: ['', 'Eco', 3 as unknown as string],
      ha: { key: 'mode' },
    },
  ],
};
// A Combined device's `ha` command takes the value of the command it points at (3.10).
const combined: Device = {
  id: '30',
  name: 'Living room',
  type: 'Combined',
  commands: [
    { id: 'c1', name: 'Input', transport: 'ir' },
    { id: 'c2', name: 'Input', transport: 'ha', ha: { device: '21', key: 'input' } },
  ],
};
const tv: Device = { id: '5', name: 'TV', type: 'IR', commands: [{ name: 'Input' }] };
const devices = [lounge, combined, tv];
const slider: HaValueSpec = { kind: 'slider' };
const select: HaValueSpec = { kind: 'select', options: ['TV', 'HDMI 2'] };

describe('haValueSpec', () => {
  it('gives a slider and a select their value, and nothing to any other command', () => {
    const [toggle, brightness, input, scene, odd, dial, mode] = lounge.commands.map(commandOf);
    expect(haValueSpec(lounge, brightness, devices)).toEqual(slider);
    expect(haValueSpec(lounge, input, devices)).toEqual(select);
    for (const command of [toggle, scene, odd, dial]) {
      expect(haValueSpec(lounge, command, devices)).toBeNull();
    }
    // An empty option or one that is not text is no option.
    expect(haValueSpec(lounge, mode, devices)).toEqual({ kind: 'select', options: ['Eco'] });
    expect(haValueSpec(tv, commandOf(tv.commands[0]), devices)).toBeNull();
    expect(haValueSpec(null, brightness, devices)).toBeNull();
    expect(haValueSpec(lounge, null, devices)).toBeNull();
  });

  it('follows a Combined device’s ha command to its target, by its slot', () => {
    expect(bindingValueSpec(combined, { command: 'Input', transport: 'ha' }, devices)).toEqual(
      select,
    );
    expect(bindingValueSpec(combined, { command: 'Input', commandId: 'c2' }, devices)).toEqual(
      select,
    );
    // The first of the name is the infrared one, as the Hub finds it.
    expect(bindingValueSpec(combined, { command: 'Input' }, devices)).toBeNull();
    // Without the target device, nothing to offer.
    expect(
      bindingValueSpec(combined, { command: 'Input', transport: 'ha' }, [combined]),
    ).toBeNull();
    expect(bindingValueSpec(lounge, {}, devices)).toBeNull();
  });
});

describe('the value field', () => {
  it('shows a slider as a percentage and a select as its option', () => {
    expect(valueText(slider, 0.6)).toBe('60');
    expect(valueText(slider, 0.125)).toBe('12.5');
    expect(valueText(slider, 0)).toBe('0');
    expect(valueText(slider, 1)).toBe('100');
    // What the Hub would refuse shows as stored.
    expect(valueText(slider, 3)).toBe('3');
    expect(valueText(slider, 'loud')).toBe('loud');
    expect(valueText(select, 'HDMI 2')).toBe('HDMI 2');
    expect(valueText(select, undefined)).toBe('');
    expect(valueText(null, 0.6)).toBe('');
  });

  it('reads a percentage from 0 to 100, and an option as it is', () => {
    expect(valueFromText(slider, '60')).toBe(0.6);
    expect(valueFromText(slider, 12.5)).toBe(0.125);
    expect(valueFromText(slider, ' 0 ')).toBe(0);
    expect(valueFromText(slider, '100')).toBe(1);
    // Kept to a tenth of a percent, as the field shows it.
    expect(valueFromText(slider, '33.33')).toBe(0.333);
    expect(valueFromText(slider, '0.04')).toBe(0);
    for (const text of ['', null, undefined, '-1', '100.5', 'abc', 'Infinity']) {
      expect(valueFromText(slider, text)).toBeUndefined();
    }
    expect(valueFromText(select, 'HDMI 2')).toBe('HDMI 2');
    expect(valueFromText(select, '')).toBeUndefined();
    expect(valueFromText(null, '60')).toBeUndefined();
  });

  it('keeps the stored value while the field still shows it', () => {
    // 0.3333 shows as 33.3, which would be saved as 0.333: kept as stored while unchanged.
    expect(formValue(slider, 0.3333, '33.3')).toEqual({ value: 0.3333 });
    expect(formValue(slider, 0.12345, '12.3')).toEqual({ value: 0.12345 });
    expect(formValue(slider, 0.3333, '40')).toEqual({ value: 0.4 });
    expect(formValue(slider, 0.3333, '')).toEqual({});
    expect(formValue(slider, undefined, '50')).toEqual({ value: 0.5 });
    // An option the catalog does not offer right now is kept: it may come back.
    expect(formValue(select, 'Old', 'Old')).toEqual({ value: 'Old' });
    expect(formValue(select, 'Old', '')).toEqual({});
    expect(formValue(select, 'Old', 'TV')).toEqual({ value: 'TV' });
    expect(formValue(null, 0.5, '50')).toEqual({});
  });

  it('says why a value would not be sent', () => {
    expect(valueProblem(slider, '')).toBe('missing');
    expect(valueProblem(slider, '120')).toBe('range');
    expect(valueProblem(slider, '60')).toBeNull();
    expect(valueProblem(select, null)).toBe('missing');
    expect(valueProblem(select, 'Radio')).toBe('option');
    expect(valueProblem(select, 'TV')).toBeNull();
    expect(valueProblem(null, '')).toBeNull();
  });
});
