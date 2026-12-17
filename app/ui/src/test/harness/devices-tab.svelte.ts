import { vi } from 'vitest';
import { CommandSender } from '../../features/devices/command-sender.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import type { HubConnectionState } from '../../lib/services/hub.svelte';
import {
  InventoryStore,
  type InventoryHttp,
  type InventoryHub,
} from '../../lib/services/inventory.svelte';
import type { ConfigFileName, Device } from '../../lib/services/types';
import { deviceStatesFromSnapshot, type DeviceStates } from '../../lib/services/wsProtocol';
import { inventoryFixture } from '../fixtures/inventory';
import { snapshotFixture } from '../fixtures/snapshot';

/** The parts of the Hub store the Devices tab reads, with the snapshot's device states. */
export class FakeDevicesHub implements InventoryHub {
  connection = $state<HubConnectionState>('connected');
  deviceStates = $state.raw<DeviceStates>(deviceStatesFromSnapshot(snapshotFixture));
  configRevisions = $state.raw<InventoryHub['configRevisions']>({});
  staleFiles = $state<ConfigFileName[]>([]);
  markFresh = vi.fn();

  /** A `config_changed` naming devices.json, counted as `HubStore` counts it. */
  changeDevices(): void {
    this.configRevisions = { devices: (this.configRevisions.devices ?? 0) + 1 };
  }
}

/**
 * The Devices tab's services on fakes: the inventory read from `devices`, commands posted to a
 * mock that accepts them, failures shown in a mock snackbar.
 */
export function devicesTab(devices: readonly Device[] = inventoryFixture.devices) {
  const hub = new FakeDevicesHub();
  const inventoryHttp = { baseUrl: '', get: vi.fn(async () => ({ devices: [...devices] })) };
  const inventory = new InventoryStore(inventoryHttp as unknown as InventoryHttp, hub);
  const http = {
    // The device remote's saved layouts: none.
    get: vi.fn(async (): Promise<unknown> => ({ ok: true, layouts: {} })),
    post: vi.fn(async (): Promise<unknown> => ({ ok: true })),
  };
  const snackbar = { show: vi.fn(() => 1) };
  const sender = new CommandSender(http as unknown as HubHttpClient, snackbar);
  return { hub, inventory, inventoryHttp, http, snackbar, sender };
}
