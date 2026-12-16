/**
 * Files of the Logitech Harmony IR archive (github.com/pickysysadmin/logitech-harmony-ir-archive),
 * as read on 2026-12-16, cut to a few entries.
 */

/** `index.json`: the manufacturers, with their folder and model count. */
export const archiveIndexFixture = [
  { c: 7, n: '1 by one', s: '1_by_one' },
  { c: 4, n: '1&1', s: '1_1' },
  { c: 2450, n: 'Sony', s: 'Sony' },
  { c: 3, n: 'Sonic Blue', s: 'Sonic_Blue' },
  { c: 1, n: '', s: 'nameless' },
  { c: 1, n: 'Escape', s: '../etc' },
];

/** `devices/Sony/index.json`: a model without a name and a padded one among them. */
export const archiveModelsFixture = [
  { f: 'device-234951.json', id: 234951, m: null },
  { f: 'BDP-S590-231542.json', id: 231542, m: '     BDP-S590' },
  { f: 'kdl-32bx328.json', id: 233481, m: ' kdl-32bx328' },
  { f: '../../index.json', id: 1, m: 'Escape' },
];

/** `devices/Sony/kdl-32bx328.json`. */
export const archiveDeviceFixture = {
  codeset: 'codesets/a0/a02716b93841c0d3.json',
  deviceType: 1,
  globalDeviceId: 233481,
  inputs: {
    list: [
      { commands: ['InputHdmi1'], name: 'HDMI 1' },
      { commands: ['InputHdmi2'], name: 'HDMI 2' },
    ],
    type: 1,
  },
  manufacturer: 'Sony',
  model: ' kdl-32bx328',
  power: { off: ['PowerOff'], on: ['PowerOn'], type: 'discrete' },
  timing: { interDeviceDelay: 500, powerOnDelay: 5000, pressMinRepeats: 3 },
};

/** `codesets/a0/a02716b93841c0d3.json`, three of its 58 commands and one without a code. */
export const archiveCodesetFixture = {
  commands: [
    {
      keycode: 'G:Sony 12 Bit:()(0xA90)():3',
      name: 'PowerOn',
      pronto: '0000 0068 000D 0000 0060 0018 0030 0018 0018 0018 0030 0018 0018 041C',
      protocol: 'Sony 12 Bit',
    },
    {
      keycode: 'G:Sony 12 Bit:()(0xF50)():3',
      name: 'PowerOff',
      pronto: '',
      protocol: 'Sony 12 Bit',
    },
    {
      keycode: 'G:Sony 12 Bit:()(0x490)():3',
      name: 'VolumeUp',
      pronto: '0000 0068 000D 0000 0060 0018 0018 0018 0030 0018 0018 0018 0018 041C',
      protocol: 'Sony 12 Bit',
    },
    { keycode: '', name: 'Broken', pronto: '' },
  ],
};
