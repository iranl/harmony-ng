import { describe, expect, it } from 'vitest';
import type { Device } from '../../../lib/services/types';
import {
  filledInputs,
  hasInputMenu,
  hasInputProblems,
  hubInputError,
  inputCommands,
  inputProblems,
  INPUTS_MAX,
  readInputs,
} from './device-inputs';

/** Device 1 of the Hub's recorded inventory (tests/fixtures/ha/inventory.json). */
const tv: Device = {
  id: '1',
  name: 'Living Room TV',
  type: 'Television',
  inputs: [{ name: 'HDMI 1', command: 'InputHdmi1' }],
  commands: [
    { name: 'PowerOn' },
    { name: 'PowerOff' },
    { name: 'InputHdmi1' },
    { name: 'VolumeUp' },
    { name: 'InputTv' },
  ],
};
const commands = inputCommands(tv);
const row = (name: string, command = 'InputHdmi1') => ({ name, command });

describe('device inputs', () => {
  it('reads the device’s list, and none when it has none or a broken one', () => {
    expect(readInputs(tv)).toEqual([{ name: 'HDMI 1', command: 'InputHdmi1' }]);
    expect(readInputs({ ...tv, inputs: undefined })).toEqual([]);
    expect(
      readInputs({ ...tv, inputs: [null, { name: 3 }] as unknown as Device['inputs'] }),
    ).toEqual([{ name: '', command: '' }]);
  });

  it('offers each of the device’s command names once', () => {
    expect(
      inputCommands({ ...tv, commands: [{ name: 'Home' }, { name: 'Home' }, 'Back'] }),
    ).toEqual(['Home', 'Back']);
  });

  it('sends the names trimmed, and leaves out the rows with nothing in them', () => {
    expect(filledInputs([row(' TV ', 'InputTv'), row('  ', ''), row('', 'InputTv')])).toEqual([
      row('TV', 'InputTv'),
      row('', 'InputTv'),
    ]);
  });

  it('checks each row as the Hub does', () => {
    const problems = inputProblems(
      [
        row('HDMI 1'),
        row('', 'InputTv'),
        row('hdmi 1', 'InputTv'),
        row('x'.repeat(64)),
        row('Tab\there'),
        row('TV', ''),
        row('Radio', 'InputRadio'),
        row('  ', ''),
      ],
      commands,
    );
    expect(problems.list).toBeUndefined();
    expect(problems.rows).toEqual({
      1: { name: 'Name the input.' },
      // A to Z without case: "hdmi 1" is "HDMI 1".
      2: { name: 'Another input has this name.' },
      3: { name: 'At most 63 bytes.' },
      4: { name: 'No control characters in a name.' },
      5: { command: 'Choose the command that selects this input.' },
      6: { command: 'The device has no command of that name.' },
    });
    // Bytes, not characters: é takes two; a command is matched without case, as the Hub does.
    expect(inputProblems([row('é'.repeat(31) + 'x', 'inputhdmi1')], commands).rows).toEqual({});
    expect(inputProblems([row('é'.repeat(32))], commands).rows).toEqual({
      0: { name: 'At most 63 bytes.' },
    });
    // Other letters keep their case: É and é are two names.
    expect(inputProblems([row('É'), row('é', 'InputTv')], commands).rows).toEqual({});
    expect(hasInputProblems(inputProblems([row('HDMI 1')], commands))).toBe(false);
  });

  it('takes an input without a command on a device with an input menu', () => {
    const menu = {
      ...tv,
      inputs: [{ name: 'HDMI 1', command: 'InputHdmi1' }, { name: 'HDMI 2' }],
      inputSwitching: { mode: 'current', open: 'Source', next: 'DirectionDown' },
    };
    const rows = readInputs(menu);
    expect(rows).toEqual([row('HDMI 1'), row('HDMI 2', '')]);
    expect(hasInputProblems(inputProblems(rows, commands, hasInputMenu(menu)))).toBe(false);
    // Without the menu nothing selects it.
    expect(hasInputMenu(tv)).toBe(false);
    expect(hasInputMenu({ ...tv, inputSwitching: null })).toBe(false);
  });

  it('allows at most 32 inputs', () => {
    const rows = Array.from({ length: INPUTS_MAX + 1 }, (_, n) => row(`In ${n}`));
    const problems = inputProblems(rows, commands);
    expect(problems.list).toBe('At most 32 inputs.');
    expect(hasInputProblems(problems)).toBe(true);
    expect(inputProblems(rows.slice(1), commands).list).toBeUndefined();
  });

  it('puts the Hub’s refusal on the row it names, among the rows as typed', () => {
    const rows = [row('', ''), row('HDMI 1'), row('HDMI 9', 'InputHdmi9')];
    const text = 'inputs[1] "HDMI 9": command "InputHdmi9" is not a command of the device';
    expect(hubInputError(text, rows)).toEqual({ row: 2, text });
    expect(hubInputError('inputs: at most 32 entries (this list has 33)', rows)).toEqual({
      text: 'inputs: at most 32 entries (this list has 33)',
    });
    // An entry past the rows, or another refusal.
    expect(hubInputError('inputs[5] "X": bad', rows)).toEqual({ text: 'inputs[5] "X": bad' });
    expect(hubInputError('stateSource: no probe', rows)).toBeNull();
  });
});
