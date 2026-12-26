import { describe, expect, it } from 'vitest';
import type { HubUpdateStatus, RfSlot } from '../../lib/services/types';
import {
  disabledPlugin,
  marketplaceFixture,
  pluginsFixture,
  runningPlugin,
} from '../../test/fixtures/plugins';
import { rfStatusFixture } from '../../test/fixtures/rfStatus';
import { hubItem, hubPending, pluginItems, remoteItems, runOrder } from './updates-plan';

const [ultimate, companion] = rfStatusFixture.slots as [RfSlot, RfSlot];
const status = (extra: Partial<HubUpdateStatus> = {}): HubUpdateStatus => ({
  current_version: '4.0.0',
  remote_version: '4.0.0',
  update_available: false,
  updating: false,
  ...extra,
});
const offered = status({ update_available: true, remote_version: '4.1.0' });
const remote = (slot: Partial<RfSlot>) => ({ slots: [{ ...ultimate, ...slot }, companion] });

describe('updates plan', () => {
  it('offers the Hub first, and holds the rest while it has an update or a repair', () => {
    expect(hubItem(offered)).toMatchObject({
      key: 'hub',
      current: '4.0.0',
      available: '4.1.0',
      state: { kind: 'ready' },
    });
    expect(hubPending(hubItem(offered)!.offer)).toBe(true);
    expect(hubPending(hubItem(status({ kernel_incomplete: true }))!.offer)).toBe(true);
    expect(hubItem(status())).toBeNull();
  });

  it('leaves a version the Hub went back from out of Update all, and holds nothing for it', () => {
    const back = { version: '4.1.0', to: '4.0.0', reason: 'hub_daemon' };
    const failed = hubItem({ ...offered, update_rolled_back: back })!;
    expect(failed).toMatchObject({
      available: '4.1.0',
      state: { kind: 'skipped', reason: 'rolled_back' },
    });
    expect(hubPending(failed.offer)).toBe(false);
    expect(runOrder([failed])).toEqual([]);

    const newer = hubItem({ ...offered, remote_version: 'v4.2.0', update_rolled_back: back })!;
    expect(newer.state).toEqual({ kind: 'ready' });
    expect(hubPending(newer.offer)).toBe(true);
  });

  it('lets another major version, which installs with the release bundle, hold nothing', () => {
    const next = hubItem(status({ next_major_version: '5.0.0' }))!;
    expect(next.state).toEqual({ kind: 'skipped', reason: 'bundle' });
    expect(hubPending(next.offer)).toBe(false);
    // A release of this major that is not published for an online update holds the rest.
    const bundle = hubItem({ ...offered, ota_installable: false })!;
    expect(bundle.state).toEqual({ kind: 'skipped', reason: 'bundle' });
    expect(hubPending(bundle.offer)).toBe(true);
  });

  it('offers a touchscreen remote the Hub’s release, locked while the Hub has an update', () => {
    const rf = remote({ sw_version: '4.0.0', ota_available: true });
    expect(remoteItems(rf, '4.1.0', false)).toEqual([
      expect.objectContaining({
        key: 'remote:1',
        current: '4.0.0',
        available: '4.1.0',
        state: { kind: 'ready' },
      }),
    ]);
    expect(remoteItems(rf, '4.1.0.24', true)[0]).toMatchObject({
      available: '4.1.0',
      state: { kind: 'locked' },
    });
    // A Companion has no screen and no RF update; a remote with nothing offered is not listed.
    expect(remoteItems(remote({ ota_available: false }), '4.1.0', false)).toEqual([]);
  });

  it('skips a remote that is not ready, with its reason, even while the Hub waits', () => {
    const low = { percent: 31, charging: false, voltage_mv: 3600, reported_at: 1, restored: false };
    expect(
      remoteItems(remote({ ota_available: true, battery: low }), '4.1.0', false)[0]!.state,
    ).toEqual({ kind: 'skipped', reason: 'battery' });
    // On its charger it may go ahead.
    expect(
      remoteItems(
        remote({ ota_available: true, battery: { ...low, charging: true } }),
        '4.1.0',
        false,
      )[0]!.state,
    ).toEqual({ kind: 'ready' });
    expect(remoteItems(remote({ needs_usb: true }), '4.1.0', true)[0]!.state).toEqual({
      kind: 'skipped',
      reason: 'usb',
    });
    expect(remoteItems(remote({ needs_kernel6: true }), '4.1.0', true)[0]!.state).toEqual({
      kind: 'skipped',
      reason: 'kernel6',
    });
  });

  it('offers each installed plugin the catalog has a newer release of, once', () => {
    const newer = { ...marketplaceFixture[0], version: '1.4.0', repository: 'https://b.example' };
    const items = pluginItems(pluginsFixture.plugins, [...marketplaceFixture, newer], false, true);
    expect(items).toEqual([
      expect.objectContaining({
        key: 'plugin:demo-tv',
        current: '1.2.0',
        available: '1.4.0',
        rebuild: false,
        state: { kind: 'ready' },
      }),
    ]);
  });

  it('offers to rebuild a plugin built for another platform, from the same release', () => {
    const entry = {
      ...marketplaceFixture[0],
      id: disabledPlugin.id,
      version: disabledPlugin.version,
    };
    expect(pluginItems([disabledPlugin], [entry], false, true)[0]).toMatchObject({
      rebuild: true,
      current: '1.0.0',
      available: '1.0.0',
    });
  });

  it('holds plugins while the Hub has an update, and needs sign-in to install them', () => {
    expect(pluginItems([runningPlugin], marketplaceFixture, true, true)[0]!.state).toEqual({
      kind: 'locked',
    });
    expect(pluginItems([runningPlugin], marketplaceFixture, false, false)[0]!.state).toEqual({
      kind: 'skipped',
      reason: 'sign_in',
    });
  });

  it('runs the ready items only: the Hub, then the remotes, then the plugins', () => {
    const plugins = pluginItems([runningPlugin], marketplaceFixture, false, true);
    const remotes = remoteItems(
      {
        slots: [
          { ...ultimate, slot: 2, ota_available: true },
          { ...ultimate, ota_available: true },
        ],
      },
      '4.1.0',
      false,
    );
    const skipped = remoteItems(remote({ slot: 3, needs_usb: true }), '4.1.0', false);
    expect(
      runOrder([...plugins, ...skipped, ...remotes, hubItem(offered)!]).map((item) => item.key),
    ).toEqual(['hub', 'remote:1', 'remote:2', 'plugin:demo-tv']);
  });
});
