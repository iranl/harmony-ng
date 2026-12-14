import { PhoneRemote } from './remote.js';

const devices = [
  ['TV', 'PowerToggle InputHdmi1 VolumeUp VolumeDown Mute'],
  [
    'Media Player',
    'Home Back Menu DirectionUp DirectionLeft DirectionRight DirectionDown Select Play Pause Rewind FastForward ChannelUp ChannelDown SkipForward Replay PageUp PageDown',
  ],
  ['Speakers', 'PowerToggle VolumeUp VolumeDown Mute'],
].map(([name, keys], i) => ({
  id: String(i + 1),
  name,
  commands: keys.split(' ').map((name) => ({ name })),
}));

const activities = ['Watch TV', 'Movie night', 'Cast a video', 'Listen to music'].map((name, i) => ({
  id: String(i + 1),
  name,
  deviceIds: i === 3 ? ['3'] : ['1', '2'],
  startSequence: i === 3 ? [] : [{ deviceId: '1', command: 'InputHdmi1' }],
}));

const app = {
  demo: true,
  activeHub: { id: 'demo', name: 'Demo Hub' },
  isHubOnline: true,
  inventory: { devices },
  deviceCommandsMap: Object.fromEntries(devices.map((d) => [d.id, d.commands])),
  activitiesData: { activities, currentId: '-1' },
  async startActivity(id) {
    await new Promise((resolve) => setTimeout(resolve, 350));
    this.activitiesData.currentId = id;
  },
  stopActivity() {
    this.activitiesData.currentId = '-1';
  },
  client: {
    sendCommand(id, command) {
      remote.notice(devices.find((d) => d.id === id).name + ' · ' + command);
    },
    setSleepTimer() {},
  },
};

const remote = new PhoneRemote(app);
remote.ready();
