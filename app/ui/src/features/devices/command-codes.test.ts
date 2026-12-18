import { describe, expect, it } from 'vitest';
import { codePlugin, codeTransport, irProtocol, sentOverBluetooth } from './command-codes';

const PRONTO = '0000 006D 0000 0002 0010 0020';

describe('irProtocol', () => {
  it('tells the infrared codes as the Hub does', () => {
    expect(irProtocol(PRONTO)).toBe('raw');
    expect(irProtocol('F9600P15ES1A0P15E')).toBe('raw');
    expect(irProtocol('G:NEC1:(1)()():3')).toBe('keycode');
  });

  it('refuses what the Hub would not send as infrared', () => {
    for (const code of [
      '0000 006D 0000',
      '0000 006D 0000 0002 0010',
      'FADE_UP',
      'F96P10',
      'G:MQTT:Play',
      'G:HID:x',
      'KEY_OK',
    ]) {
      expect(irProtocol(code)).toBeUndefined();
    }
  });
});

describe('codePlugin', () => {
  it('reads the plugin id a code names, as the Hub does', () => {
    expect(codePlugin('PLUGIN:alpha:ok')).toBe('alpha');
    expect(codePlugin('plugin:alpha:ok')).toBe('alpha');
    expect(codePlugin('PLUGIN:beta')).toBe('beta');
    expect(codePlugin('PLUGIN:sam_tv-2:up')).toBe('sam_tv-2');
  });

  it('reads no id the Hub refuses', () => {
    for (const code of ['PLUGIN:al.pha:ok', 'PLUGIN::ok', `PLUGIN:${'a'.repeat(64)}`, 'ok']) {
      expect(codePlugin(code)).toBeUndefined();
    }
  });
});

describe('codeTransport', () => {
  it('tells the transport a code plainly belongs to, as the Hub does', () => {
    expect(codeTransport('PLUGIN:sonos:play')).toBe('plugin');
    expect(codeTransport('G:MQTT')).toBe('mqtt');
    expect(codeTransport('hid:07:0028')).toBe('bluetooth');
    expect(codeTransport('G:HID 16 Bit:()(07000052)():1')).toBe('bluetooth');
    expect(codeTransport('PS3:0B')).toBe('bluetooth');
    expect(codeTransport('BT:SCRIPT:Home')).toBe('bluetooth');
    expect(codeTransport('HTTP:GET /on')).toBe('network');
    expect(codeTransport(PRONTO)).toBe('ir');
  });

  it('cannot tell an action alone, a broadcast or a typo', () => {
    for (const code of ['volume_up', 'BLEADV:01', 'KEY_OK', '']) {
      expect(codeTransport(code)).toBeUndefined();
    }
  });
});

describe('sentOverBluetooth', () => {
  it('takes the keyboard, PS3 and broadcast codes and the link commands', () => {
    expect(sentOverBluetooth({ name: 'OK', keyCode: 'HID:07:0052' })).toBe(true);
    expect(sentOverBluetooth({ name: 'OK', raw: 'G:HID 16 Bit:()(07000052)():1' })).toBe(true);
    expect(sentOverBluetooth({ name: 'Eject', raw: 'PS3:16' })).toBe(true);
    expect(sentOverBluetooth({ name: 'Beacon', raw: 'BLEADV:0201' })).toBe(true);
    expect(sentOverBluetooth({ name: 'Login', raw: 'BT:SCRIPT:KEY tab' })).toBe(true);
    expect(sentOverBluetooth({ name: 'connect' })).toBe(true);
    expect(sentOverBluetooth({ name: 'BT_DISCONNECT' })).toBe(true);
  });

  it('leaves infrared and other codes alone', () => {
    expect(sentOverBluetooth({ name: 'Mute', raw: PRONTO })).toBe(false);
    expect(sentOverBluetooth({ name: 'Mute', raw: 'G:NEC1:(1)()():3' })).toBe(false);
    expect(sentOverBluetooth({ name: 'Reconnect', raw: 'KEY_OK' })).toBe(false);
  });
});
