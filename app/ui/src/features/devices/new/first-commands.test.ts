import { describe, expect, it } from 'vitest';
import type { Device } from '../../../lib/services/types';
import { commandsCards } from './first-commands';

const device = (type: string, changes: Partial<Device> = {}): Device => ({
  id: '7',
  name: 'TV',
  type,
  commands: [],
  ...changes,
});
const paths = (of: Device) => commandsCards(of).map(({ path }) => path);

describe('commandsCards', () => {
  it('offers the ways to get infrared codes, each on its creator', () => {
    expect(commandsCards(device('IR')).map(({ title, path }) => [title, path])).toEqual([
      ['Learn from its remote', '/devices/7/commands/add/ir/learn'],
      ['Search the databases', '/devices/7/commands/add/ir/archive'],
      ['Paste a code', '/devices/7/commands/add/ir/paste'],
    ]);
  });

  it('offers the connection and command form of an HTTP or a TCP device', () => {
    expect(paths(device('HTTP'))).toEqual(['/devices/7/commands/add/http']);
    expect(commandsCards(device('TCP'))).toMatchObject([
      { path: '/devices/7/commands/add/tcp', title: 'Add TCP commands' },
    ]);
  });

  it('offers each transport of a Combined device, in its order', () => {
    const combined = device('Combined', { transports: ['bt', 'ir', 'mqtt', 'plugin'] });
    expect(paths(combined)).toEqual([
      '/devices/7/commands/add/bt',
      '/devices/7/commands/add/ir/learn',
      '/devices/7/commands/add/ir/archive',
      '/devices/7/commands/add/ir/paste',
      '/devices/7/commands/add/mqtt',
      '/devices/7/commands/add/plugin',
    ]);
  });
});
