/**
 * Files of the community infrared databases, cut down from real ones: Flipper-IRDB
 * (TVs/Samsung/Samsung_BN59-01315J.ir), probonopd/irdb (codes/LG/TV/4,-1.csv), lirc-remotes
 * (remotes/sony/RM-ED009.lircd.conf) and SmartIR (codes/media_player/1000.json,
 * codes/climate/1000.json, docs/CLIMATE.md), with a few signals added for the cases they lack.
 */

export const flipperFixture = `Filetype: IR signals file
Version: 1
#
# SAMSUNG BN59-01315J TV REMOTE
#
name: Power
type: parsed
protocol: Samsung32
address: 07 00 00 00
command: E6 00 00 00
#
name: Input
type: parsed
protocol: NECext
address: 86 FF 00 00
command: 2A D5 00 00
#
name: Scene
type: parsed
protocol: NECext
address: 7A 85 00 00
command: 41 3C 00 00
#
name: Pure direct
type: parsed
protocol: NECext
address: 7A 85 00 00
command: 42 00 00 00
#
name: Mute
type: parsed
protocol: NEC
address: 04 00 00 00
command: 09 00 00 00
#
name: Netflix
type: raw
frequency: 38000
duty_cycle: 0.330000
data: 9024 4512 579 552 579 1694 579 40000 9024
#
name: Teletext
type: parsed
protocol: RC5
address: 00 00 00 00
command: 3C 00 00 00
`;

export const irdbCsvFixture = `functionname,protocol,device,subdevice,function
POWER,NEC1,4,-1,8
"VOL+, louder",NEC1,4,,2
SAT,NECx1,7,7,1
TV/AV,NECx2,7,-1,11
GUIDE,NEC1-f16,4,-1,300
SLEEP,Sony12,1,-1,54
`;

export const lircFixture = `#
# brand: Sony
# model no. of remote control: RM-ED009
#
begin remote

  name  Sony_RM-ED009-12
  bits           12
  flags SPACE_ENC|CONST_LENGTH
  eps            30
  aeps          100

  header       2478   476
  one          1276   513
  zero          660   513
  gap          44664
  toggle_bit_mask 0x0

      begin codes
          KEY_POWER                0xA90                     #  Was: power
          KEY_MUTE                 0x290
      end codes

end remote

begin remote
  name  Philips_RC5_and_min_repeat
  bits  13
  flags RC5|CONST_LENGTH
  one   889 889
  zero  889 889
  gap   113792
      begin codes
          KEY_STANDBY  0x100C
      end codes
end remote

begin remote
  name  Learned
  flags RAW_CODES
  frequency 36000
  gap 50000
      begin raw_codes
          name KEY_OK
             9000 4500 560 560
             560
          name KEY_BACK
             900 900
      end raw_codes
end remote
`;

export const smartIrMediaFixture = JSON.stringify({
  manufacturer: 'Philips',
  supportedModels: ['26PFL560H'],
  supportedController: 'Broadlink',
  commandsEncoding: 'Base64',
  commands: {
    off: 'JgAaAB0dOx4cHhweHR4cHhw8HR0dHhweOzsdAA0FAAAAAAAAAAAAAAAAAAA=',
    on: 'JgAcABweHR07HhweHR0dHhw8HR0dHhweHB4dHhwADQUAAAAAAAAAAAAAAAA=',
    _comment: 'not a command',
    sources: { hdmi_1: '0000 006D 0002 0000 0157 00AC 0015 0689' },
    twice: [
      'JgAaAB0dOx4cHhweHR4cHhw8HR0dHhweOzsdAA0FAAAAAAAAAAAAAAAAAAA=',
      '0000 006D 0002 0000 0157 00AC 0015 0689',
    ],
    broken: 'not base64 at all',
  },
});

export const smartIrClimateFixture = JSON.stringify({
  manufacturer: 'Toyotomi',
  supportedController: 'ESPHome',
  commandsEncoding: 'Raw',
  operationModes: ['cool', 'fan_only'],
  commands: {
    off: [9000, -4500, 560, -560, 560],
    cool: { auto: { '16': '[-1000, 9000, -4500, 560, -560, 560]' } },
    fan_only: { low: '9000 -4500 560 -560 560' },
  },
});

/** A code per state: signed timings whose last mark tells them apart. */
const acCode = (n: number) => [9000, -4500, 560, -560, 560 + n * 10];

/**
 * A SmartIR air conditioner (codes/climate), in the shape of climate/1000.json: modes, fan
 * speeds, a swing level for one mode, temperatures, and a state whose code another state shares.
 */
export const smartIrAcFixture = JSON.stringify({
  manufacturer: 'Toyotomi',
  supportedController: 'Broadlink',
  commandsEncoding: 'Raw',
  minTemperature: 16,
  maxTemperature: 30,
  operationModes: ['cool', 'heat', 'fan_only'],
  fanModes: ['low', 'high'],
  commands: {
    off: acCode(0),
    cool: {
      low: { '16': acCode(1), '17': acCode(2) },
      high: { '16': acCode(3), '17': acCode(2) },
    },
    heat: { low: { on: { '24': acCode(4), '30': acCode(5) } } },
    fan_only: { high: acCode(6) },
  },
});

export const smartIrXiaomiFixture = JSON.stringify({
  supportedController: 'Xiaomi',
  commandsEncoding: 'Raw',
  commands: { off: 'Z6WvAQIBHQaAAwAA' },
});

export const flipperTreeFixture = {
  sha: 'abc',
  truncated: false,
  tree: [
    { path: 'TVs', type: 'tree' },
    { path: 'TVs/Samsung/Samsung_BN59-01315J.ir', type: 'blob' },
    { path: 'TVs/LG/LG_AKB75095307.ir', type: 'blob' },
    { path: 'TVs/LG/README.md', type: 'blob' },
    { path: '../escape.ir', type: 'blob' },
  ],
};

export const irdbIndexFixture = `LG/TV/4,-1.csv
Sony/TV/1,-1.csv
3M/Video Projector/134,-1.csv
index
`;

export const smartIrDocFixture = `## Available codes for climate devices:
Below are the code files created by the people in the community.

#### Toyotomi
| Code | Supported Models | Controller |
| ------------- | -------------------------- | ------------- |
| [1000](../codes/climate/1000.json) | AKIRA GAN/GAG-A128 VL | Broadlink  |
| [1001](../codes/climate/1000.json) | AKIRA GAN/GAG A135FW ML<br>GAN A160 | Broadlink |

#### Philips
[1003](../codes/media_player/1003.json)|32PFS6908/12|Broadlink

#### Panasonic
| [1020](../codes/climate/1020.json) | CS-CE7HKEW <b>(Swing mode)</b> | Broadlink  |
| [9999](https://example.com/codes/climate/9999.json) | Elsewhere | Broadlink |
`;
