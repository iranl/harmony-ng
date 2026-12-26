/**
 * The four tabs and their main sub-pages, against a Hub that answers with the test fixtures, each
 * with a text it shows only once its data is in: a test never reads a load error or "not found".
 */
export const screens: Record<string, string> = {
  '/remote': 'TV · On',
  '/remote/edit/1001': 'Add a section',
  '/activities': 'Listen to Music',
  '/activities/1001/edit': 'Current icon',
  '/activities/new': 'What do you want to call it?',
  '/devices': 'Media Player',
  '/devices/hidden': 'Projector',
  '/devices/2001': 'Panel-1',
  '/devices/2001/commands': 'PowerOff',
  '/devices/2001/settings': 'Convert to combined device',
  '/devices/new': 'How does the Hub control it?',
  '/devices/new/type/commands/2006': 'Learn from its remote',
  '/devices/tools/ir-lab': 'PowerOff',
  '/settings': '3 installed',
  '/settings/app': 'Licences',
  '/settings/hub': 'Hub name',
  '/settings/hubs': 'Test Hub',
  '/settings/network': 'HomeNet',
  '/settings/bluetooth': 'btstack',
  '/settings/remotes': 'Harmony Ultimate',
  '/settings/remotes/1': 'Brightness',
  '/settings/remotes/1/buttons/1001': 'Push to remote',
  '/settings/integrations': '192.0.2.50:1883',
  '/settings/plugins': 'Demo TV',
  '/settings/backup': 'Full backup',
  '/settings/users': 'guest',
  '/settings/system': 'Watch TV (1001)',
};

/** Sheets and dialogs, open over their screen and its scrim. */
export const overlays: { screen: string; button: string; name: string; role?: 'alertdialog' }[] = [
  { screen: '/remote', button: 'Fix it', name: 'Something not right?' },
  { screen: '/devices/2001/commands', button: 'Send all', name: 'Send all: TV' },
  { screen: '/devices/2001/commands', button: 'Edit PowerOn', name: 'Edit PowerOn' },
  { screen: '/activities/1001/edit', button: 'More icons', name: 'Icon' },
  { screen: '/settings/remotes/1', button: 'Lights Kodi', name: 'Lights' },
  { screen: '/settings/users', button: 'Add an account', name: 'Add an account' },
  { screen: '/remote/edit/1001', button: 'Copy from', name: 'Copy to the web remote' },
  { screen: '/settings/remotes/1/buttons/1001', button: 'Copy from', name: 'Copy to slot 1' },
  {
    screen: '/settings/remotes/1/buttons/1001',
    button: 'Import channels',
    name: 'Import channels',
  },
  {
    screen: '/settings/remotes',
    button: 'Unpair all',
    name: 'Unpair every remote?',
    role: 'alertdialog',
  },
];
