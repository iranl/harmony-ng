import { describe, expect, it } from 'vitest';
import type { BtAdaptersInfo } from '../../../lib/services/types';
import {
  adapterName,
  adaptersConfig,
  adaptersShown,
  addAdapter,
  canPage,
  defaultDeviceAdapter,
  isAdaptersInfo,
  nextAdapterId,
  removeAdapter,
  sameAdapters,
  setLabel,
  setRole,
  unlistedAdapters,
} from './bt-adapters';

const ROLES_DEFAULT = {
  ble_remote: 'default',
  hid_host: 'default',
  page: 'default',
  adv: 'default',
};

const single: BtAdaptersInfo = {
  ok: true,
  multi: false,
  configured: false,
  adapters: [
    { id: 'default', hci: 'hci0', roles: ['ble_remote', 'hid_host', 'page', 'adv'], running: true },
  ],
  roles: ROLES_DEFAULT,
  present: [{ hci: 'hci0', addr: '00:1A:7D:00:00:01', bus: 'uart', up: true, adapter: 'default' }],
};

const two: BtAdaptersInfo = {
  ok: true,
  multi: true,
  configured: true,
  adapters: [
    {
      id: 'default',
      hci: 'hci0',
      label: 'Internal',
      roles: ['ble_remote', 'adv'],
      running: true,
      manufacturer: 10,
    },
    {
      id: 'usb1',
      addr: '00:1B:DC:00:00:02',
      label: 'Dongle',
      roles: ['hid_host', 'page'],
      running: false,
    },
  ],
  roles: { ble_remote: 'default', hid_host: 'usb1', page: 'usb1', adv: 'default' },
  present: [
    { hci: 'hci0', addr: '00:1A:7D:00:00:01', bus: 'uart', up: true, adapter: 'default' },
    { hci: 'hci1', addr: '00:1B:DC:00:00:02', bus: 'usb', up: false, adapter: 'usb1' },
  ],
};

describe('bt adapters', () => {
  it('takes only an answer of the adapters route', () => {
    expect(isAdaptersInfo(two)).toBe(true);
    expect(isAdaptersInfo({ ok: true, running: true, hosts: [] })).toBe(false);
    expect(isAdaptersInfo(undefined)).toBe(false);
  });

  it('shows the section with a second adapter configured or plugged in', () => {
    expect(adaptersShown(null)).toBe(false);
    expect(adaptersShown(single)).toBe(false);
    expect(adaptersShown(two)).toBe(true);
    const plugged = { ...single, present: two.present };
    expect(adaptersShown(plugged)).toBe(true);
  });

  it('edits what the Hub answered without its live fields', () => {
    expect(adaptersConfig(two)).toEqual({
      adapters: [
        { id: 'default', hci: 'hci0', label: 'Internal' },
        { id: 'usb1', addr: '00:1B:DC:00:00:02', label: 'Dongle' },
      ],
      roles: two.roles,
    });
    expect(adapterName({ id: 'usb1', label: ' ' })).toBe('usb1');
  });

  it('adds a plugged-in adapter by its address under the next free id', () => {
    const config = adaptersConfig({ ...single, present: two.present });
    const unlisted = unlistedAdapters(config, two.present);
    expect(unlisted.map((each) => each.hci)).toEqual(['hci1']);
    const added = addAdapter(config, unlisted[0]!);
    expect(added.adapters[1]).toEqual({ id: 'usb1', addr: '00:1B:DC:00:00:02' });
    expect(nextAdapterId(added)).toBe('usb2');
    expect(unlistedAdapters(added, two.present)).toEqual([]);
    let full = added;
    for (let i = 0; i < 5; i++)
      full = addAdapter(full, { ...unlisted[0]!, addr: `00:00:00:00:00:0${i}` });
    expect(full.adapters).toHaveLength(4);
  });

  it('gives the jobs of a removed adapter back to default, never removes default', () => {
    const config = adaptersConfig(two);
    const removed = removeAdapter(config, 'usb1');
    expect(removed.adapters.map((each) => each.id)).toEqual(['default']);
    expect(removed.roles).toEqual(ROLES_DEFAULT);
    expect(removeAdapter(config, 'default')).toBe(config);
  });

  it('sets labels and jobs', () => {
    const config = adaptersConfig(two);
    expect(setLabel(config, 'usb1', '  CSR  ').adapters[1]).toEqual({
      id: 'usb1',
      addr: '00:1B:DC:00:00:02',
      label: 'CSR',
    });
    expect(setLabel(config, 'usb1', '').adapters[1]).toEqual({
      id: 'usb1',
      addr: '00:1B:DC:00:00:02',
    });
    const moved = setRole(config, 'page', 'default');
    expect(moved.roles.page).toBe('default');
    expect(sameAdapters(config, adaptersConfig(two))).toBe(true);
    expect(sameAdapters(config, moved)).toBe(false);
  });

  it('knows which controller can wake a console', () => {
    expect(canPage(two, 'default')).toBe(true);
    expect(canPage(two, 'usb1')).toBeNull();
    const intel = { ...two, adapters: [{ ...two.adapters[1]!, manufacturer: 2 }] };
    expect(canPage(intel, 'usb1')).toBe(false);
  });

  it('names the adapter a device without its own goes to', () => {
    expect(defaultDeviceAdapter(two)?.id).toBe('usb1');
    expect(defaultDeviceAdapter(single)?.id).toBe('default');
  });
});
