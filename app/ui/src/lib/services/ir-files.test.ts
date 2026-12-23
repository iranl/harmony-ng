import { describe, expect, it } from 'vitest';
import {
  flipperFixture,
  irdbCsvFixture,
  lircFixture,
  smartIrAcFixture,
  smartIrClimateFixture,
  smartIrMediaFixture,
  smartIrXiaomiFixture,
} from '../../test/fixtures/communityIr';
import {
  necKeycode,
  rawFromBroadlink,
  rawFromPronto,
  rawFromSignedTimings,
  rawFromTimings,
  joinRaw,
} from './ir-codes';
import {
  parseFlipper,
  parseIrdbCsv,
  parseIrFile,
  parseLirc,
  parseSmartIr,
  uniqueCommands,
  type IrFileCommand,
} from './ir-files';

const names = (commands: readonly IrFileCommand[]) => commands.map(({ name }) => name);

describe('community infrared files', () => {
  it('reads a Flipper file: NEC-family signals as keycodes, raw ones as raw codes', () => {
    expect(parseFlipper(flipperFixture)).toEqual([
      // Samsung32 with Samsung's header.
      {
        name: 'Power',
        code: necKeycode('samsung', 7, 7, 0xe6),
        kind: 'keycode',
        protocol: 'Samsung32',
      },
      // NECext gives its subdevice and both command bytes; a second byte of 00 is the
      // complement; plain NEC has the device's complement as its subdevice.
      {
        name: 'Input',
        code: necKeycode('nec', 0x86, 0xff, 0x2a),
        kind: 'keycode',
        protocol: 'NECext',
      },
      {
        name: 'Scene',
        code: necKeycode('nec', 0x7a, 0x85, 0x41, 0x3c),
        kind: 'keycode',
        protocol: 'NECext',
      },
      {
        name: 'Pure direct',
        code: necKeycode('nec', 0x7a, 0x85, 0x42),
        kind: 'keycode',
        protocol: 'NECext',
      },
      { name: 'Mute', code: necKeycode('nec', 4, 251, 9), kind: 'keycode', protocol: 'NEC' },
      {
        name: 'Netflix',
        code: rawFromTimings(38_000, [9024, 4512, 579, 552, 579, 1694, 579, 40000, 9024]),
        kind: 'raw',
      },
      { name: 'Teletext', code: '', kind: 'unsupported', problem: 'protocol', protocol: 'RC5' },
    ]);
    // A signal without a name, or of no known type, is left out.
    expect(parseFlipper('name:\ntype: raw\ndata: 1 2 3 4\n#\nname: X\ntype: other\n')).toEqual([]);
  });

  it('reads an irdb CSV file: NEC-family rows as keycodes, quoted names kept', () => {
    expect(parseIrdbCsv(irdbCsvFixture)).toEqual([
      { name: 'POWER', code: necKeycode('nec', 4, 251, 8), kind: 'keycode', protocol: 'NEC1' },
      // An empty subdevice is the device's complement too.
      {
        name: 'VOL+, louder',
        code: necKeycode('nec', 4, 251, 2),
        kind: 'keycode',
        protocol: 'NEC1',
      },
      // NECx has Samsung's header, and the device itself as its default subdevice.
      { name: 'SAT', code: necKeycode('samsung', 7, 7, 1), kind: 'keycode', protocol: 'NECx1' },
      { name: 'TV/AV', code: necKeycode('samsung', 7, 7, 11), kind: 'keycode', protocol: 'NECx2' },
      // A 16-bit function, which no keycode here holds.
      { name: 'GUIDE', code: '', kind: 'unsupported', problem: 'protocol', protocol: 'NEC1-f16' },
      { name: 'SLEEP', code: '', kind: 'unsupported', problem: 'protocol', protocol: 'Sony12' },
    ]);
    expect(parseIrdbCsv('"say ""hi""",NEC1,300,-1,1\n')).toEqual([
      // A device number above a byte is no NEC code.
      { name: 'say hi', code: '', kind: 'unsupported', problem: 'malformed', protocol: 'NEC1' },
    ]);
  });

  it('reads a LIRC file: space-encoded codes and raw codes as raw codes', () => {
    const commands = parseLirc(lircFixture);
    expect(names(commands)).toEqual(['KEY_POWER', 'KEY_MUTE', 'KEY_STANDBY', 'KEY_OK', 'KEY_BACK']);
    // 0xA90 on 12 bits after the header; the gap fills a frame to 44,664 µs (CONST_LENGTH). A
    // Sony receiver acts on a repeated frame only: the code holds three.
    const frame = [
      2478, 476, 1276, 513, 660, 513, 1276, 513, 660, 513, 1276, 513, 660, 513, 660, 513, 1276, 513,
      660, 513, 660, 513, 660, 513, 660, 25683,
    ];
    expect(commands[0]).toEqual({
      name: 'KEY_POWER',
      code: rawFromTimings(38_000, [...frame, ...frame, ...frame]),
      kind: 'raw',
      protocol: 'LIRC',
    });
    expect(commands[2]).toEqual({
      name: 'KEY_STANDBY',
      code: '',
      kind: 'unsupported',
      problem: 'protocol',
      protocol: 'RC5',
    });
    expect(commands[3]).toEqual({
      name: 'KEY_OK',
      code: rawFromTimings(36_000, [9000, 4500, 560, 560, 560]),
      kind: 'raw',
      protocol: 'LIRC raw',
    });
    // A raw code too short for the Hub has no code.
    expect(commands[4]).toMatchObject({ name: 'KEY_BACK', code: '', problem: 'malformed' });
  });

  it('reads the options of a LIRC remote: pre and post data, a trailing mark, reversed bits', () => {
    const remote = (settings: string) =>
      parseLirc(`begin remote\n${settings}\nbegin codes\nK 0x1\nend codes\nend remote`)[0];
    const pulse = (bit: number) => (bit ? [1000, 2000] : [500, 2000]);
    const base = 'bits 2\none 1000 2000\nzero 500 2000\ngap 30000';
    expect(remote(`${base}\npre_data_bits 1\npre_data 0x1\nptrail 400`).code).toBe(
      rawFromTimings(38_000, [...pulse(1), ...pulse(0), ...pulse(1), 400, 30000]),
    );
    expect(remote(`${base}\nflags SPACE_ENC|REVERSE\npost_data_bits 1\npost_data 0x0`).code).toBe(
      rawFromTimings(38_000, [...pulse(1), ...pulse(0), 500, 32000]),
    );
    // A trailing mark without a gap gets the end gap, so a repeated frame starts with its mark;
    // min_repeat 1 sends the frame twice.
    const frame = [...pulse(0), ...pulse(1), 400, 100_000];
    expect(remote('bits 2\none 1000 2000\nzero 500 2000\nptrail 400\nmin_repeat 1').code).toBe(
      rawFromTimings(38_000, [...frame, ...frame]),
    );
    // Without one and zero there is nothing to build the code from.
    expect(remote('bits 2\nflags SPACE_ENC').code).toBe('');
    // A setting this reader does not build (a lead, pre or post pulse, a foot): not sent; one
    // of 0 changes nothing.
    expect(remote(`${base}\nplead 600`)).toMatchObject({
      code: '',
      problem: 'protocol',
      protocol: 'plead',
    });
    expect(remote(`${base}\nplead 0\npre 0 0\nfoot 0 0`).code).toBe(remote(base).code);
    // A remote with NEC's short repeat signal repeats with it, not the whole code: one frame.
    expect(remote(`${base}\nmin_repeat 2\nrepeat 9000 2250`).code).toBe(remote(base).code);
    // A value that is no number cannot be sent either.
    expect(
      parseLirc(`begin remote\n${base}\nbegin codes\nK oops\nend codes\nend remote`)[0].code,
    ).toBe('');
  });

  it('sends three frames of Sony timings, however the file splits the bits', () => {
    const sony = (settings: string) =>
      parseLirc(
        `begin remote\nheader 2400 600\none 1200 600\nzero 600 600\ngap 45000\nflags SPACE_ENC|CONST_LENGTH\n${settings}\nbegin codes\nK 0x0\nend codes\nend remote`,
      )[0].code;
    const frames = (code: string) => (code.match(/P960S258/g) ?? []).length;
    // Twelve bits as 11 and a trailing mark, or as 8 and 4 bits of post data.
    expect(frames(sony('bits 11\nptrail 600'))).toBe(3);
    expect(frames(sony('bits 8\npost_data_bits 4\npost_data 0x0'))).toBe(3);
    expect(frames(sony('bits 15'))).toBe(3);
    // Another count of bits is no Sony code.
    expect(frames(sony('bits 14'))).toBe(1);
  });

  it('reads a SmartIR file: Broadlink, Pronto and lists of codes, states as names', () => {
    const off = 'JgAaAB0dOx4cHhweHR4cHhw8HR0dHhweOzsdAA0FAAAAAAAAAAAAAAAAAAA=';
    const pronto = '0000 006D 0002 0000 0157 00AC 0015 0689';
    expect(parseSmartIr(smartIrMediaFixture)).toEqual([
      { name: 'Off', code: rawFromBroadlink(off), kind: 'broadlink' },
      {
        name: 'On',
        code: rawFromBroadlink('JgAcABweHR07HhweHR0dHhw8HR0dHhweHB4dHhwADQUAAAAAAAAAAAAAAAA='),
        kind: 'broadlink',
      },
      { name: 'Sources Hdmi 1', code: pronto, kind: 'pronto' },
      {
        name: 'Twice',
        code: joinRaw([rawFromBroadlink(off), rawFromPronto(pronto)]),
        kind: 'broadlink',
      },
      {
        name: 'Broken',
        code: '',
        kind: 'unsupported',
        problem: 'malformed',
        protocol: 'Broadlink',
      },
    ]);
  });

  it('reads signed raw timings, and leaves another controller’s codes unsent', () => {
    const raw = rawFromSignedTimings([9000, -4500, 560, -560, 560]);
    expect(parseSmartIr(smartIrClimateFixture)).toEqual([
      { name: 'Off', code: raw, kind: 'raw' },
      {
        name: 'Cool Auto 16',
        code: raw,
        kind: 'raw',
        climates: [{ mode: 'cool', fan: 'auto', swing: '', temp: 16 }],
      },
      {
        name: 'Fan only Low',
        code: raw,
        kind: 'raw',
        climates: [{ mode: 'fan_only', fan: 'low', swing: '', temp: null }],
      },
    ]);
    expect(parseSmartIr(smartIrXiaomiFixture)).toEqual([
      // Raw text that holds no timings: the controller it is for, which is no Broadlink.
      { name: 'Off', code: '', kind: 'unsupported', problem: 'protocol', protocol: 'Xiaomi' },
    ]);
    expect(parseSmartIr('{"commands":{"a":"G:NEC1:(1)()():3"}}')).toEqual([
      { name: 'A', code: 'G:NEC1:(1)()():3', kind: 'keycode' },
    ]);
    expect(parseSmartIr('not json')).toEqual([]);
    expect(parseSmartIr('{"commands": 3}')).toEqual([]);
  });

  it('gives each state of an air conditioner file, and joins the states of a shared code', () => {
    const states = parseIrFile('smartir', smartIrAcFixture).map(({ name, climates }) => [
      name,
      climates,
    ]);
    expect(states).toEqual([
      ['Off', undefined],
      ['Cool Low 16', [{ mode: 'cool', fan: 'low', swing: '', temp: 16 }]],
      [
        'Cool Low 17',
        [
          { mode: 'cool', fan: 'low', swing: '', temp: 17 },
          // Cool High 17 has the same code: one command sets both states.
          { mode: 'cool', fan: 'high', swing: '', temp: 17 },
        ],
      ],
      ['Cool High 16', [{ mode: 'cool', fan: 'high', swing: '', temp: 16 }]],
      // Shown, skipped: its state is with Cool Low 17.
      ['Cool High 17', undefined],
      ['Heat Low On 24', [{ mode: 'heat', fan: 'low', swing: 'on', temp: 24 }]],
      ['Heat Low On 30', [{ mode: 'heat', fan: 'low', swing: 'on', temp: 30 }]],
      ['Fan only High', [{ mode: 'fan_only', fan: 'high', swing: '', temp: null }]],
    ]);
    // A file without operationModes sets no states.
    expect(parseSmartIr(smartIrMediaFixture).some(({ climates }) => climates)).toBe(false);
  });

  it('keeps a code once, says which command has it, and makes names unique', () => {
    const code = (name: string, value: string): IrFileCommand => ({
      name,
      code: value,
      kind: value ? 'raw' : 'unsupported',
    });
    expect(
      uniqueCommands([
        code('Power', 'F1'),
        code('Power again', 'f1'),
        code('Power', 'F2'),
        code('POWER', 'F3'),
        code('Odd', ''),
        code('Odd', ''),
      ]),
    ).toEqual([
      code('Power', 'F1'),
      { ...code('Power again', ''), problem: 'same', sameAs: 'Power' },
      code('Power 2', 'F2'),
      code('POWER 3', 'F3'),
      code('Odd', ''),
      code('Odd', ''),
    ]);
    // Names are cleaned as the Hub stores them, and a file is read by its own format.
    expect(names(parseIrFile('irdb', 'a|b "c"\\d\t e,NEC1,4,-1,8\n'))).toEqual(['a b c d e']);
    // Three states with one code are one command, the others skipped.
    expect(
      parseIrFile('smartir', smartIrClimateFixture).map(({ name, sameAs }) => [name, sameAs]),
    ).toEqual([
      ['Off', undefined],
      ['Cool Auto 16', 'Off'],
      ['Fan only Low', 'Off'],
    ]);
  });

  it('says a code is too long: more timings than the Hub takes, or more time', () => {
    const flipper = (data: string) =>
      parseFlipper(`name: X\ntype: raw\nfrequency: 38000\ndata: ${data}\n`)[0];
    const pairs = (count: number) => Array(count).fill('560 560').join(' ');
    expect(flipper(pairs(1024)).kind).toBe('raw');
    expect(flipper(pairs(1025))).toMatchObject({ code: '', problem: 'long' });
    // 9.5 s at most (ir_encoder.c, IR_MAX_SEQUENCE_US); a timing holds 1.05 s.
    expect(flipper(Array(9).fill('1000 1000000').join(' ')).kind).toBe('raw');
    expect(flipper(Array(10).fill('1000 1000000').join(' '))).toMatchObject({ problem: 'long' });
    expect(flipper('9000 4500')).toMatchObject({ code: '', problem: 'malformed' });
    // A list of codes that are too long together.
    const list = Array(2).fill(Array(700).fill([560, -560]).flat());
    const joined = { commands: { A: list.map((each) => rawFromSignedTimings(each)) } };
    expect(parseSmartIr(JSON.stringify(joined))[0]).toMatchObject({ code: '', problem: 'long' });
  });
});
