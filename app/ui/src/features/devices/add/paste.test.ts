import { describe, expect, it } from 'vitest';
import { rawFromSignedTimings } from '../../../lib/services/ir-codes';
import { pastedCode, pasteProblem } from './paste';

describe('pasted codes', () => {
  it('keeps Pronto hex, a raw code and a keycode as they are, on one line', () => {
    expect(pastedCode(' 0000 006D 0002 0000\n0157 00AC 0015 0689 ')).toBe(
      '0000 006D 0002 0000 0157 00AC 0015 0689',
    );
    expect(pastedCode('F9470P2328S1194P230S230')).toBe('F9470P2328S1194P230S230');
    expect(pastedCode('G:NEC1:(4)()(8):3')).toBe('G:NEC1:(4)()(8):3');
  });

  it('turns timings in microseconds into a raw code', () => {
    const raw = rawFromSignedTimings([9000, -4500, 560, -560]);
    expect(pastedCode('9000 -4500 560 -560')).toBe(raw);
    expect(pastedCode('[+9000, -4500, 560, -560]')).toBe(raw);
    expect(pastedCode('9000 4500 560 560')).toBe(rawFromSignedTimings([9000, 4500, 560, 560]));
  });

  it('refuses what the Hub cannot send: too few timings, words, another kind of code', () => {
    expect(pastedCode('9000 -4500 560')).toBe('');
    expect(pastedCode('9000 -4500 abc 560')).toBe('');
    expect(pastedCode('HID:0C:00E9')).toBe('');
    expect(pastedCode('G:MQTT:PowerOn')).toBe('');
    expect(pastedCode('0000 006D 0002')).toBe('');
    // A Pronto code cut short is not read as timings.
    expect(pastedCode('0000 0067 0000 0015 0060')).toBe('');
    expect(pasteProblem('  ')).toBe('command_add.paste_required');
    expect(pasteProblem('hello')).toBe('command_add.paste_unreadable');
    expect(pasteProblem('9000 -4500 560 -560')).toBeNull();
  });
});
