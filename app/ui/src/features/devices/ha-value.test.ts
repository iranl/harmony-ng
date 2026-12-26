import { describe, expect, it } from 'vitest';
import { commandOf } from '../../lib/services/devices';
import type { Device, DeviceCommand } from '../../lib/services/types';
import {
  bindingValueSpec,
  boundProblem,
  boundText,
  boundValue,
  changeOf,
  formValue,
  haValueSpec,
  heldWith,
  nameWithStep,
  replacedBySlider,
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
const degrees = (low: number, high: number, step: number, unit = '°C'): HaValueSpec => ({
  kind: 'slider',
  range: { low, high, step, unit },
});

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

  it('gives a thermostat’s target its range, and a percentage without a whole one', () => {
    const spec = (fields: object) => {
      const command = { name: 'Temperature', kind: 'slider', ha: { key: 't' }, ...fields };
      const heating = { ...lounge, id: '22', commands: [command] } as Device;
      const both = {
        ...combined,
        commands: [{ name: 'Heat', transport: 'ha', ha: { device: '22', key: 't' } }],
      } as Device;
      const own = haValueSpec(heating, commandOf(heating.commands[0]!), [heating]);
      // A Combined device's ha command has the range of the command it points at.
      expect(bindingValueSpec(both, { command: 'Heat' }, [heating, both])).toEqual(own);
      return own;
    };
    expect(spec({ range: [15, 32], step: 0.5, unit: '°C' })).toEqual(degrees(15, 32, 0.5));
    expect(spec({ range: [-23, -15], step: 1, unit: '°C' })).toEqual(degrees(-23, -15, 1));
    for (const fields of [
      { range: [2000, 6535] }, // a light's white
      { range: [15, 32], step: 0.5 },
      { range: [15, 32], unit: '°C' },
      { range: [32, 15], step: 0.5, unit: '°C' },
      { range: [15], step: 0.5, unit: '°C' },
      { range: ['15', 32], step: 0.5, unit: '°C' },
      { range: [15, 32], step: 0, unit: '°C' },
      { step: 0.5, unit: '°C' },
    ]) {
      expect(spec(fields)).toEqual(slider);
    }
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

  it('shows and reads a thermostat’s target in its degrees, on its steps', () => {
    const heating = degrees(15, 32, 0.5);
    expect(valueText(heating, 0)).toBe('15');
    expect(valueText(heating, 1)).toBe('32');
    // As the Elite sends 22.5, in thousandths, and as this field stores it.
    expect(valueText(heating, 0.441)).toBe('22.5');
    expect(valueText(heating, 0.441176)).toBe('22.5');
    expect(valueText(heating, 3)).toBe('3');
    expect(valueText(heating, 'warm')).toBe('warm');
    expect(valueFromText(heating, '15')).toBe(0);
    expect(valueFromText(heating, 32)).toBe(1);
    expect(valueFromText(heating, '22.5')).toBe(0.441176);
    expect(valueFromText(heating, '22.4')).toBe(0.441176);
    for (const text of ['', '14.9', '32.5', '60', 'abc']) {
      expect(valueFromText(heating, text)).toBeUndefined();
    }
    // The last step of a range that ends between two.
    expect(valueText(degrees(7.5, 35.2, 0.5), 1)).toBe('35');
    expect(valueFromText(degrees(7.5, 35.2, 0.5), '35.2')).toBeCloseTo(27.5 / 27.7, 6);
    // Every step of a thermostat comes back as it was typed.
    for (const [low, high, step] of [
      [15, 32, 0.5],
      [17, 30, 1],
      [-23, -15, 1],
      [5, 40, 0.1],
      [45, 95, 1],
    ] as const) {
      const spec = degrees(low, high, step);
      for (let i = 0; low + i * step <= high + 1e-9; i++) {
        const text = String(Number((low + i * step).toFixed(3)));
        expect(valueText(spec, valueFromText(spec, text))).toBe(text);
      }
    }
  });

  it('keeps the stored value while the field still shows it', () => {
    // A target set from a remote, in thousandths: the same degrees, so not stored anew.
    expect(formValue(degrees(15, 32, 0.5), 0.441, '22.5')).toEqual({ value: 0.441 });
    expect(formValue(degrees(15, 32, 0.5), 0.441, '23')).toEqual({ value: 0.470588 });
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
    expect(valueProblem(degrees(15, 32, 0.5), '60')).toBe('range');
    expect(valueProblem(degrees(15, 32, 0.5), '21')).toBeNull();
    expect(valueProblem(degrees(-23, -15, 1), '-18')).toBeNull();
    expect(valueProblem(select, null)).toBe('missing');
    expect(valueProblem(select, 'Radio')).toBe('option');
    expect(valueProblem(select, 'TV')).toBeNull();
    expect(valueProblem(null, '')).toBeNull();
  });
});

describe('a slider changed by a step (docs/API.md 12.4 `by`)', () => {
  const lamp: Device = {
    id: '40',
    name: 'Lamp',
    type: 'HomeAssistant',
    commands: [
      { name: 'BrightnessUp', kind: 'button', ha: { key: 'bright_up' } },
      { name: 'Brightness', kind: 'slider', by: true, ha: { key: 'brightness' } },
      { name: 'White', kind: 'slider', by: true, range: [2000, 6500], ha: { key: 'color_temp' } },
      { name: 'Color', kind: 'slider', ha: { key: 'hue' } },
      {
        name: 'Temperature',
        kind: 'slider',
        by: true,
        range: [15, 32],
        step: 0.5,
        unit: '°C',
        ha: { key: 'temperature' },
      },
    ],
  };
  const command = (name: string) =>
    lamp.commands.map(commandOf).find((each) => each.name === name)!;
  const specOf = (name: string, device = lamp) => haValueSpec(device, command(name), [device]);
  const level = specOf('Brightness');
  const heat = specOf('Temperature');

  it('has the steps of the slider’s own unit, where the catalog marks it', () => {
    expect(level).toEqual({ kind: 'slider', by: { unit: '%', step: 1, max: 100 } });
    expect(specOf('White')).toEqual({ kind: 'slider', by: { unit: 'K', step: 1, max: 4500 } });
    expect(heat).toMatchObject({ by: { unit: '°C', step: 0.5, max: 17 } });
    expect(specOf('Color')).toEqual({ kind: 'slider' });
  });

  it('has them on a Combined device’s command through its target', () => {
    const both: Device = {
      id: '41',
      name: 'Both',
      type: 'Combined',
      commands: [{ name: 'Dim', transport: 'ha', ha: { device: '40', key: 'brightness' } }],
    };
    expect(bindingValueSpec(both, { command: 'Dim' }, [lamp, both])).toEqual(level);
  });

  it('shows and reads a step, rounded to the slider’s own', () => {
    expect(boundText(level, { by: -5 })).toBe('by -5');
    expect(boundText(level, { value: 0.6 })).toBe('60');
    expect(boundText(level, undefined)).toBe('');
    expect(changeOf(level, 'by -5')).toEqual({ sign: '-', amount: '5' });
    expect(changeOf(level, '-5')).toBeNull();
    // an option of a list can be any text
    expect(changeOf(select, 'by +5')).toBeNull();

    expect(boundValue(level, {}, 'by -5')).toEqual({ by: -5 });
    expect(boundValue(level, {}, 'by +2.4')).toEqual({ by: 2 });
    expect(boundValue(level, {}, 'by +0.2')).toEqual({ by: 1 });
    expect(boundValue(heat, {}, 'by +0.5')).toEqual({ by: 0.5 });
    expect(boundValue(heat, {}, 'by -1.3')).toEqual({ by: -1.5 });
    expect(boundValue(specOf('White'), {}, 'by +250')).toEqual({ by: 250 });
  });

  it('stores a value or a step, never both, and keeps the one it still shows', () => {
    expect(boundValue(level, { by: 2.4 }, 'by +2.4')).toEqual({ by: 2.4 });
    expect(boundValue(level, { by: 5 }, '40')).toEqual({ value: 0.4 });
    expect(boundValue(level, { value: 0.4 }, 'by +5')).toEqual({ by: 5 });
    // a slider the catalog no longer marks
    expect(boundValue(slider, { by: 5 }, 'by +5')).toEqual({ by: 5 });
    expect(boundValue(slider, {}, 'by +5')).toEqual({});
  });

  it.each([
    ['by +', 'missing'],
    ['by +0', 'by_range'],
    ['by +101', 'by_range'],
    ['by --5', 'by_range'],
    ['by +x', 'by_range'],
    ['by +100', null],
    ['140', 'range'],
  ])('says why %j would not be sent: %s', (text, problem) => {
    expect(boundProblem(level, text)).toBe(problem);
    if (problem) expect(boundValue(level, {}, text)).toEqual({});
  });

  it('has nothing against the stored step it still shows, which is sent, also above the range', () => {
    // Stored while the slider's range was wider.
    const heating: HaValueSpec = {
      kind: 'slider',
      range: { low: 15, high: 25, step: 0.5, unit: '°C' },
      by: { unit: '°C', step: 0.5, max: 10 },
    };
    const stored = { by: -12 };
    expect(boundValue(heating, stored, 'by -12')).toEqual(stored);
    expect(boundProblem(heating, 'by -12', stored)).toBeNull();
    expect(boundProblem(heating, 'by +12', stored)).toBe('by_range');
    expect(boundProblem(heating, 'by -13', stored)).toBe('by_range');
    expect(boundProblem(heating, 'by -12', { value: 0.5 })).toBe('by_range');
    // Not offered now is still said: the Hub sends nothing for it.
    expect(boundProblem(slider, 'by -12', stored)).toBe('no_by');
  });

  it('names a command with its step', () => {
    const range = { low: 15, high: 32, step: 0.5, unit: '°C' };
    expect(nameWithStep('Brightness', level, 5)).toBe('Brightness +5 %');
    expect(nameWithStep('Temperature', { kind: 'slider', range }, -0.5)).toBe(
      'Temperature -0.5 °C',
    );
    expect(nameWithStep('Brightness', slider, -5)).toBe('Brightness -5');
    expect(nameWithStep('Brightness', level, undefined)).toBe('Brightness');
  });

  it('says that a step is not offered now', () => {
    expect(boundProblem(slider, 'by +5')).toBe('no_by');
  });

  it('replaces the buttons of a fixed step only where the slider takes one', () => {
    const plain: Device = {
      ...lamp,
      commands: lamp.commands.map((each) => ({ ...commandOf(each), by: undefined })),
    };
    expect(replacedBySlider(lamp, command('BrightnessUp'))).toBe(true);
    expect(replacedBySlider(lamp, command('Brightness'))).toBe(false);
    expect(replacedBySlider(plain, command('BrightnessUp'))).toBe(false);
    expect(replacedBySlider({ ...lamp, type: 'IR' }, command('BrightnessUp'))).toBe(false);
    // The catalog dropped the slider and kept the buttons.
    const dropped: Device = {
      ...lamp,
      commands: lamp.commands
        .map(commandOf)
        .map((each) =>
          each.name === 'Brightness' ? { ...each, ha: { ...each.ha, exported: false } } : each,
        ),
    };
    expect(replacedBySlider(dropped, command('BrightnessUp'))).toBe(false);
  });

  it('leaves a media player its standard volume buttons', () => {
    const player: Device = {
      ...lamp,
      commands: [
        { name: 'VolumeUp', kind: 'button', ha: { key: 'volume_up' } },
        { name: 'VolumeDown', kind: 'button', ha: { key: 'volume_down' } },
        { name: 'Volume', kind: 'slider', by: true, ha: { key: 'volume' } },
      ],
    };
    const [up, down] = player.commands.map(commandOf);
    expect(replacedBySlider(player, up!)).toBe(false);
    expect(replacedBySlider(player, down!)).toBe(false);
  });

  it('takes the largest amount its hint names', () => {
    const spec = (low: number, high: number, step: number): HaValueSpec | null => {
      const target = { name: 'T', kind: 'slider', range: [low, high], step, unit: '°C', by: true };
      const heater: Device = { ...lamp, commands: [target as DeviceCommand] };
      return haValueSpec(heater, target as DeviceCommand, [heater]);
    };
    expect(boundValue(spec(16, 32.8, 0.1), {}, 'by +16.8')).toEqual({ by: 16.8 });
    expect(boundValue(spec(5, 32.9, 0.5), {}, 'by -27.9')).toEqual({ by: -27.9 });
  });

  it('knows what a held key does with a step', () => {
    const auto = { mode: 'auto', repeats: true };
    expect(heldWith(auto, level, 'by +5')).toEqual(auto);
    expect(heldWith(auto, level, '60')).toBe(auto);
    const target: HaValueSpec = {
      kind: 'slider',
      range: { low: 15, high: 32, step: 1, unit: '°C' },
    };
    expect(heldWith(auto, target, 'by +1')?.repeats).toBe(false);
    // A command set to send once per press does so with a step too.
    const once = { mode: 'fire_once', repeats: false };
    expect(heldWith(once, level, 'by +5')).toEqual(once);
  });
});
