import { beforeEach, describe, expect, it } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { Device } from '../../lib/services/types';
import {
  lamp,
  movieActivity,
  receiver,
  remoteDevicesFixture,
  streamer,
  tv,
} from '../../test/fixtures/remote';
import {
  activityDevices,
  bindKeys,
  commandKeyName,
  digitCommand,
  holdRepeats,
  keyTarget,
  numberDevices,
  roleKey,
  type KeyBindings,
} from './keys';

/** Each bound role as `device: command`. */
function summary(bindings: KeyBindings): Record<string, string> {
  return Object.fromEntries(
    Object.entries(bindings).map(([role, { device, command }]) => [
      role,
      `${device.name}: ${command.name}`,
    ]),
  );
}

describe('bindKeys', () => {
  it('offers explicit page keys while retaining the legacy channel fallback', () => {
    const box: Device = { ...streamer, commands: ['PageUp', 'PageDown'] };
    const bindings = bindKeys([box]);
    expect(bindings.pageUp?.command.name).toBe('PageUp');
    expect(bindings.pageDown?.command.name).toBe('PageDown');
    expect(bindings.channelUp?.command.name).toBe('PageUp');
    expect(bindings.channelDown?.command.name).toBe('PageDown');
  });

  it('takes navigation from the source, sound from the receiver and channels from the TV', () => {
    expect(summary(bindKeys([receiver, streamer, tv]))).toEqual({
      power: 'Living Room TV: PowerToggle',
      input: 'Living Room TV: Source',
      home: 'Streaming Box: Home',
      guide: 'Living Room TV: Guide',
      info: 'Living Room TV: Info',
      menu: 'Streaming Box: Menu',
      back: 'Streaming Box: Back',
      up: 'Streaming Box: DirectionUp',
      // The streaming box has no Exit: the next device that has one gives it.
      exit: 'Living Room TV: Exit',
      volumeUp: 'AV Receiver: VolumeUp',
      left: 'Streaming Box: DirectionLeft',
      select: 'Streaming Box: Select',
      right: 'Streaming Box: DirectionRight',
      channelUp: 'Living Room TV: ChannelUp',
      volumeDown: 'AV Receiver: VolumeDown',
      replay: 'Streaming Box: SkipBack',
      down: 'Streaming Box: DirectionDown',
      channelDown: 'Living Room TV: ChannelDown',
      mute: 'AV Receiver: Mute',
      rewind: 'Streaming Box: Rewind',
      // A lone PlayPause is Play's: one command, one key.
      play: 'Streaming Box: PlayPause',
      fastForward: 'Streaming Box: FastForward',
      red: 'Living Room TV: Red',
      green: 'Living Room TV: Green',
      yellow: 'Living Room TV: Yellow',
      blue: 'Living Room TV: Blue',
    });
  });

  it('gives a device alone every key it has, with names spelled any way', () => {
    const device: Device = {
      id: '1',
      name: 'Box',
      type: 'IR',
      commands: ['Volume+', 'volume_down', 'Cursor Up', 'Exit'],
    };

    expect(summary(bindKeys([device]))).toEqual({
      volumeUp: 'Box: Volume+',
      volumeDown: 'Box: volume_down',
      up: 'Box: Cursor Up',
      // Back is first to look for Exit, on a device without Back.
      back: 'Box: Exit',
    });
  });
});

describe('commandKeyName', () => {
  it('reads + as up and - as down, case and punctuation ignored', () => {
    expect(['Volume+', 'volume_up', 'VolumeUp', 'VOLUME UP'].map(commandKeyName)).toEqual(
      Array(4).fill('volumeup'),
    );
    expect(commandKeyName('Channel-')).toBe('channeldown');
  });
});

describe('holdRepeats', () => {
  it('repeats volume, channel, arrows and seeking, not toggles or confirmations', () => {
    const repeating = ['VolumeUp', 'Vol-', 'ChannelDown', 'PageUp', 'DirectionLeft', 'FastForward'];
    const once = ['PowerToggle', 'Mute', 'Select', 'OK', 'PlayPause', 'InputHdmi1', 'Home'];

    expect(repeating.filter((name) => holdRepeats({ name }))).toEqual(repeating);
    expect(once.filter((name) => holdRepeats({ name }))).toEqual([]);
  });

  it('follows the hold behaviour set on the command, and a legacy arrow caption', () => {
    expect(holdRepeats({ name: 'Mute', commandClass: 'repeatable' })).toBe(true);
    expect(holdRepeats({ name: 'VolumeUp', commandClass: 'fire_once' })).toBe(false);
    expect(holdRepeats({ name: 'Nav1' }, '▲')).toBe(true);
  });

  it('never repeats a toggle, whatever its caption says', () => {
    expect(holdRepeats({ name: 'Mute' }, 'VOL -')).toBe(false);
  });
});

describe('digits', () => {
  it('finds a digit under the names the legacy keypad took', () => {
    const device: Device = {
      id: '1',
      name: 'Box',
      type: 'IR',
      commands: ['1', 'Number2', 'num 3', 'Digit_4', 'Number10', 'Num55'],
    };

    expect([1, 2, 3, 4, 5, 0].map((digit) => digitCommand(device, digit)?.name)).toEqual([
      '1',
      'Number2',
      'num 3',
      'Digit_4',
      undefined,
      undefined,
    ]);
  });

  it('offers the devices that have digits', () => {
    expect(numberDevices(remoteDevicesFixture)).toEqual([streamer, tv]);
  });
});

describe('activityDevices', () => {
  it('takes the activity devices and those its sequences name, stored as text too', () => {
    const activity = {
      ...movieActivity,
      deviceIds: ['3001'],
      startSequence: [{ type: 'Command', deviceId: '3002', command: 'Home' }],
      stopSequence: 'Command|3004|Toggle|0|0\nDelay|0|500',
    };

    expect(activityDevices(activity, remoteDevicesFixture)).toEqual([receiver, streamer, lamp]);
  });

  it('gives every device to an activity that names none', () => {
    expect(activityDevices({ ...movieActivity, deviceIds: [] }, remoteDevicesFixture)).toEqual(
      remoteDevicesFixture,
    );
    // A delay is stored with the device id 0, which is no device.
    const delays = { ...movieActivity, deviceIds: [], startSequence: 'Delay|0|500' };
    expect(activityDevices(delays, remoteDevicesFixture)).toEqual(remoteDevicesFixture);
  });
});

describe('keys and their targets', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  it('says where a key sends, or that no device has it', () => {
    const bindings = bindKeys([receiver, streamer, tv]);

    expect(keyTarget(roleKey('select', bindings))).toBe('OK → Streaming Box · Select');
    expect(roleKey('volumeUp', bindings).repeats).toBe(true);
    expect(roleKey('stop', bindings)).toMatchObject({
      role: 'stop',
      binding: null,
      repeats: false,
    });
    expect(keyTarget(roleKey('stop', bindings))).toBe('Stop: no device here has this key');
  });
});
