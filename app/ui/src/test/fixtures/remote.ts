import type { Activity, Device } from '../../lib/services/types';

const named = (...names: string[]) => names.map((name) => ({ name }));

/**
 * The devices of a living room as a Hub holds them (docs/API.md 3.1), with the command names real
 * device files use: an infrared receiver for the sound, a Bluetooth streaming box that navigates
 * and a TV with channels, colour keys and digits named `Number1`.
 */
export const receiver: Device = {
  id: '3001',
  name: 'AV Receiver',
  type: 'IR',
  commands: named(
    'PowerToggle',
    'VolumeUp',
    'VolumeDown',
    'Mute',
    'DirectionUp',
    'Enter',
    'Back',
    'InputHdmi1',
  ),
};

export const streamer: Device = {
  id: '3002',
  name: 'Streaming Box',
  type: 'BT',
  bdaddr: 'AA:BB:CC:DD:EE:01',
  commands: named(
    'DirectionUp',
    'DirectionDown',
    'DirectionLeft',
    'DirectionRight',
    'Select',
    'Back',
    'Home',
    'Menu',
    'PlayPause',
    'Rewind',
    'FastForward',
    'SkipBack',
    '1',
    '2',
  ),
};

export const tv: Device = {
  id: '3003',
  name: 'Living Room TV',
  type: 'IR',
  commands: [
    ...named(
      'PowerToggle',
      'ChannelUp',
      'ChannelDown',
      'Guide',
      'Info',
      'Exit',
      'Red',
      'Green',
      'Yellow',
      'Blue',
      'Source',
    ),
    ...Array.from({ length: 10 }, (_, digit) => ({ name: `Number${digit}` })),
  ],
};

/** A device the activity does not use. */
export const lamp: Device = { id: '3004', name: 'Lamp', type: 'MQTT', commands: named('Toggle') };

/**
 * A set-top box driven over MQTT (docs/API.md 3.1, 8.1 "MQTT-type devices"), outside the
 * activity: each command publishes a pulse on the device's topic.
 */
export const setTopBox: Device = {
  id: '3005',
  name: 'Ziggo Box',
  type: 'MQTT',
  mqttEnabled: true,
  mqttTopic: '{base_topic}/button/{device}/{command}',
  mqttPulseMs: 1000,
  commands: named('TVGuide', 'Home', 'PowerToggle'),
};

export const remoteDevicesFixture: Device[] = [receiver, streamer, tv, lamp];

/** An activity of the three devices, docs/API.md 4.1. */
export const movieActivity: Activity = {
  id: '1101',
  name: 'Watch a Movie',
  type: 'Custom',
  order: 1,
  deviceIds: ['3001', '3002', '3003'],
  startSequence: [],
  stopSequence: [],
};

export const radioActivity: Activity = {
  id: '1102',
  name: 'Radio',
  type: 'Custom',
  order: 2,
  deviceIds: ['3001'],
  startSequence: [],
  stopSequence: [],
};
