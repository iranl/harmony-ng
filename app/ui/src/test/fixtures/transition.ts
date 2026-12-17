import type { Activity, Device } from '../../lib/services/types';
import { inventoryFixture } from './inventory';

const [tv, player, projector, receiver, lamp] = inventoryFixture.devices;

/**
 * The devices of {@link inventoryFixture}, made to cover every power rule of the transition
 * simulator: the TV turns on and off by its commands (500 ms between devices, 1.5 s warm-up), the
 * media player and the projector by their toggle (no delay between devices: 250 ms), the receiver
 * by its own sequences (0 ms between devices, 2 s warm-up) and the lamp stays on.
 */
export const transitionDevices: Device[] = [
  tv,
  player,
  projector,
  {
    ...receiver,
    interDeviceDelay: 0,
    powerOnDelay: 2000,
    powerOnSequence: [
      { type: 'Command', deviceId: '2004', command: 'Play', delay: 0 },
      { type: 'Delay', deviceId: '0', command: '', delay: 0 },
    ],
    powerOffSequence: [{ type: 'Command', command: 'Play', delay: 600 }],
  },
  // A power command and a warm-up, neither of which counts while it stays on.
  {
    ...lamp,
    isPowerAlwaysOn: true,
    powerOnDelay: 900,
    commands: [...lamp.commands, { name: 'PowerToggle' }],
  },
];

/** Shaped like `GET /api/activities` (docs/API.md 4.1 and 4.6). */
export const watchTv: Activity = {
  id: '1001',
  name: 'Watch TV',
  order: 1,
  deviceIds: ['2001', '2004'],
  startSequence: [
    { id: 0, type: 'Command', deviceId: '2001', command: 'PowerOn', delay: 0, order: 0 },
    { id: 1, type: 'Delay', deviceId: '0', command: '', delay: 1500, order: 1 },
    { id: 2, type: 'Command', deviceId: '2001', command: 'Input HDMI 1', order: 2 },
    { id: 3, type: 'Switched', deviceId: '0', command: 'Switched', delay: 0, order: 3 },
    { id: 4, type: 'Command', deviceId: '2004', command: 'Play', delay: 100, order: 4 },
    { id: 5, type: 'Delay', deviceId: '0', command: '', order: 5 },
    { id: 6, type: 'Command', deviceId: '2004', command: 'Play', delay: 0, order: 6 },
  ],
  stopSequence: [
    { id: 0, type: 'Command', deviceId: '2002', command: 'KEY_ENTER', delay: 300, order: 0 },
    { id: 1, type: 'Switched', deviceId: '0', command: 'Switched', delay: 0, order: 1 },
    { id: 2, type: 'Command', deviceId: '2001', command: 'PowerOff', delay: 0, order: 2 },
  ],
};

/** Shares the receiver with Watch TV, names an unknown device and the lamp, has no Switched step. */
export const music: Activity = {
  id: '1002',
  name: 'Listen to Music',
  order: 2,
  deviceIds: ['2002', '2004', '2005', '2999'],
  startSequence: [
    { type: 'Command', deviceId: '2002', command: 'PowerToggle', delay: 0 },
    { type: 'Delay', deviceId: '0', command: '', delay: 700 },
    { type: 'Command', deviceId: '2004', command: 'Play', delay: 400 },
  ],
  stopSequence: [{ type: 'Command', deviceId: '2004', command: 'Play' }],
};

/** Its sequences start with their Switched step: everything runs in the background. */
export const movie: Activity = {
  id: '1003',
  name: 'Movie',
  order: 3,
  deviceIds: ['2003'],
  startSequence: [
    { type: 'Switched', deviceId: '0', command: 'Switched' },
    { type: 'Command', deviceId: '2003', command: 'PowerToggle', delay: 900 },
  ],
  stopSequence: [
    { type: 'ActivitySwitched', deviceId: '0', command: '' },
    { type: 'Delay', deviceId: '0', command: '', delay: 200 },
    { type: 'Command', deviceId: '2003', command: 'PowerToggle' },
  ],
};

/** No device and no step. */
export const empty: Activity = {
  id: '1004',
  name: 'Empty',
  order: 4,
  deviceIds: [],
  startSequence: [],
  stopSequence: [],
};

/** The Power off entry, with its own sequences, as the Hub lists it when it has one. */
export const powerOffEntry: Activity = {
  id: '-1',
  name: 'PowerOff',
  order: 0,
  deviceIds: [],
  startSequence: [{ type: 'Command', deviceId: '2005', command: 'Toggle', delay: 0 }],
  stopSequence: [{ type: 'Delay', deviceId: '0', command: '', delay: 120 }],
};

export const transitionActivities: Activity[] = [watchTv, music, movie, empty];
