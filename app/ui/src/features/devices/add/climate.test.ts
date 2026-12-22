import { describe, expect, it } from 'vitest';
import { parseIrFile } from '../../../lib/services/ir-files';
import { smartIrAcFixture, smartIrMediaFixture } from '../../../test/fixtures/communityIr';
import {
  climateLabel,
  climateMatch,
  climateOptions,
  firstChoice,
  type ClimateChoice,
} from './climate';
import { REMOTE_COMMANDS_MAX } from '../devices';

const commands = parseIrFile('smartir', smartIrAcFixture).filter(({ code }) => code !== '');
const options = climateOptions(commands)!;
const matching = (choice: ClimateChoice) =>
  commands.filter((command) => climateMatch(command, choice)).map(({ name }) => name);

describe('air conditioner picker', () => {
  it('offers the modes, fan speeds, swing and temperature range of the file’s states', () => {
    expect(options).toEqual({
      modes: ['cool', 'heat', 'fan_only'],
      fans: ['low', 'high'],
      swings: ['on'],
      min: 16,
      max: 30,
    });
    // Not a climate file, or one whose states have no temperature.
    expect(climateOptions(parseIrFile('smartir', smartIrMediaFixture))).toBeNull();
    expect(
      climateOptions([{ climates: [{ mode: 'fan_only', fan: '', swing: '', temp: null }] }]),
    ).toEqual({ modes: ['fan_only'], fans: [], swings: [], min: null, max: null });
  });

  it('ticks the codes of the states picked, and always the ones that set no state', () => {
    expect(matching(options)).toEqual(commands.map(({ name }) => name));
    expect(matching({ ...options, modes: ['cool'] })).toEqual([
      'Off',
      'Cool Low 16',
      'Cool Low 17',
      'Cool High 16',
    ]);
    // A code that sets two states is in when one of them is.
    expect(matching({ ...options, modes: ['cool'], fans: ['high'] })).toEqual([
      'Off',
      'Cool Low 17',
      'Cool High 16',
    ]);
    expect(matching({ ...options, modes: ['heat'], max: 25 })).toEqual(['Off', 'Heat Low On 24']);
    expect(matching({ ...options, modes: ['heat'], swings: [] })).toEqual(['Off']);
    // A state without a temperature is in whatever the range.
    expect(matching({ ...options, modes: ['fan_only'], min: 29, max: 29 })).toEqual([
      'Off',
      'Fan only High',
    ]);
    expect(matching({ ...options, modes: [] })).toEqual(['Off']);
  });

  it('opens with every state, or with no mode when the file has more codes than a remote takes', () => {
    expect(firstChoice(options, REMOTE_COMMANDS_MAX)).toBe(options);
    expect(firstChoice(options, REMOTE_COMMANDS_MAX + 1)).toEqual({ ...options, modes: [] });
    expect(climateLabel('fan_only')).toBe('fan only');
  });
});
