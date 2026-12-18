<script lang="ts" module>
  /** What a slot's buttons and menu ask the page to do. */
  export type SlotAction = 'pair' | 'wake' | 'sleep' | 'pull' | 'refresh' | 'unpair' | 'update';
</script>

<script lang="ts">
  import { getButtonMap } from '../../../lib/services/button-maps';
  import type { RfHttp } from '../../../lib/services/rf';
  import { emptyButtonMap } from './button-map';
  import moreIcon from '@phosphor-icons/core/assets/regular/dots-three-vertical.svg?raw';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Menu, { type MenuItem } from '../../../lib/components/Menu.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import { formatNumber, formatRelativeTime, t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { remoteIcon } from '../../../lib/icons/remote';
  import type { RfSlot } from '../../../lib/services/types';
  import {
    ackPercent,
    batteryReport,
    hasAddress,
    isRemote,
    lastSeenAgo,
    mayRunHubBuild,
    slotKind,
    updateOffer,
    type OtaView,
  } from '../../../lib/services/rf-status';
  import { remoteName, slotSummary } from './slot-summary';

  interface Props {
    slot: RfSlot;
    http: RfHttp;
    mapRevision: number;
    hubAddress: string | undefined;
    /** The version of the Hub's configuration, which an in-sync remote reports too. */
    hubConfigVersion: number | undefined;
    /** The Hub's own version: a development build changes what an update offer means. */
    hubVersion: string | undefined;
    /** The RF update, whichever slot it is for. */
    ota: OtaView;
    /** This slot's update stopped while it was sending. */
    stopped: boolean;
    /** RF actions are refused while a remote receives its firmware. */
    locked: boolean;
    /** A second update cannot start yet. */
    updateLocked: boolean;
    onaction: (action: SlotAction) => void;
  }

  let {
    slot,
    http,
    hubAddress,
    mapRevision,
    hubConfigVersion,
    hubVersion,
    ota,
    stopped,
    locked,
    updateLocked,
    onaction,
  }: Props = $props();

  // Check on pairing, a reported version change or a Hub map change.
  // Link counter polls and battery updates keep the same identity.
  const mapIdentity = $derived(
    isRemote(slot)
      ? JSON.stringify([
          hubAddress,
          slot.slot,
          slot.rf_address,
          slot.address,
          slot.config_version,
          mapRevision,
        ])
      : null,
  );
  const slotNumber = $derived(slot.slot);
  let emptyMap = $state(false);
  $effect(() => {
    emptyMap = false;
    if (!mapIdentity) return;
    let current = true;
    void getButtonMap(http, slotNumber)
      .then((map) => {
        if (current) emptyMap = emptyButtonMap(map);
      })
      .catch(() => {
        // A failed read is not an empty slot. The editor reports errors and offers retry.
      });
    return () => {
      current = false;
    };
  });

  const kind = $derived(slotKind(slot));
  const name = $derived(remoteName(slot));
  const battery = $derived(batteryReport(slot));
  const offer = $derived(updateOffer(slot));
  const sync = $derived(t(slot.in_sync === false ? 'status.sync_pending' : 'status.in_sync'));
  const ownOta = $derived(ota.slot === slot.slot && ota.phase !== 'idle');

  const batteryText = $derived(
    battery
      ? t(battery.charging ? 'rf.battery_charging' : 'rf.battery_level', {
          percent: battery.percent,
          voltage: formatNumber(battery.voltage_mv / 1000, { maximumFractionDigits: 2 }),
        })
      : t('rf.battery_waiting'),
  );

  const subtitle = $derived(
    kind === 'empty' ? t('rf.empty') : slotSummary(slot, t('rf.slot', { slot: slot.slot })),
  );

  const moreIconPaths = phosphorPaths(moreIcon);

  const lastSeen = $derived.by(() => {
    const ago = lastSeenAgo(slot.link?.last_seen_s ?? -1);
    return ago
      ? formatRelativeTime(-ago.value, ago.unit, { numeric: 'auto' })
      : t('rf.last_seen_never');
  });

  const linkText = $derived.by(() => {
    const link = slot.link;
    if (!link) return '';
    const percent = ackPercent(link);
    const lines = [
      t('rf.link_counts', {
        frames: formatNumber(link.frames_rx),
        acked:
          percent === null ? '–' : t('rf.acked', { percent, count: formatNumber(link.acked_sent) }),
        retries: formatNumber(link.retries),
        naks: formatNumber(link.naks),
      }),
    ];
    if (link.key_events > 0) {
      lines.push(
        t('rf.keys_lost', {
          lost: formatNumber(link.key_events_lost),
          count: formatNumber(link.key_events),
        }),
      );
    }
    return lines.join(' · ');
  });

  const otaText = $derived.by(() => {
    switch (ota.phase) {
      case 'preparing':
        return t('rf.ota_preparing');
      case 'sending':
        return t('rf.ota_sending', {
          percent: ota.percent,
          sent: formatNumber(ota.sentKb),
          total: formatNumber(ota.totalKb),
        });
      case 'installing':
        return t('rf.ota_installing');
      case 'failed':
        return t('rf.ota_failed', { error: ota.error });
      default:
        return '';
    }
  });

  const menuItems = $derived<MenuItem[]>([
    ...(kind === 'screen'
      ? [
          { id: 'wake', label: t('rf.wake'), disabled: locked },
          { id: 'sleep', label: t('rf.sleep'), disabled: locked },
          { id: 'pull', label: t('rf.pull'), disabled: locked },
        ]
      : []),
    { id: 'refresh', label: t('rf.refresh') },
    { id: 'unpair', label: t('rf.unpair'), disabled: locked },
  ]);
</script>

<ListGroup label={t('rf.slot', { slot: slot.slot })}>
  <ListRow title={kind === 'empty' ? t('rf.slot', { slot: slot.slot }) : name} {subtitle}>
    {#snippet leading()}
      <IconTile active={ownOta}>
        {#snippet icon()}<Icon paths={remoteIcon.regular} />{/snippet}
      </IconTile>
    {/snippet}
    {#snippet trailing()}
      {#if kind === 'empty'}
        <Button
          size="small"
          variant="tonal"
          disabled={locked}
          aria-label={t('rf.pair_slot', { slot: slot.slot })}
          onclick={() => onaction('pair')}
        >
          {t('rf.pair')}
        </Button>
      {:else}
        <Menu
          label={t('rf.actions', { slot: slot.slot })}
          items={menuItems}
          onselect={(id) => onaction(id as SlotAction)}
        >
          {#snippet trigger()}<Icon paths={moreIconPaths} />{/snippet}
        </Menu>
      {/if}
    {/snippet}
  </ListRow>

  {#if kind !== 'empty'}
    {#if kind === 'screen'}
      <ListRow title={t('rf.firmware')} value={slot.sw_version ?? t('rf.unknown')} />
      <ListRow
        title={t('rf.settings_version')}
        value={`v${slot.config_version ?? 0}${slot.in_sync === false ? ` / v${hubConfigVersion ?? 0}` : ''} · ${sync}`}
      />
      <ListRow title={t('rf.battery')} value={batteryText} />
    {/if}
    <ListRow
      title={t('rf.address')}
      value={hasAddress(slot.address) ? slot.address : t('rf.none')}
    />
    <ListRow title={t('rf.last_seen')} value={lastSeen} />
    {#if linkText}
      <ListRow title={t('rf.link')} subtitle={linkText} />
    {/if}

    {#if ownOta}
      <li class="ota">
        {#if ota.phase === 'sending'}
          <Progress
            label={t('rf.update_progress', { slot: slot.slot })}
            variant="stepped"
            value={ota.sentChunks}
            max={Math.max(1, ota.totalChunks)}
          />
        {:else if ota.phase === 'preparing'}
          <Progress label={t('rf.update_progress', { slot: slot.slot })} />
        {/if}
        <p class:error={ota.phase === 'failed'}>{otaText}</p>
      </li>
    {:else if stopped}
      <li class="ota"><p class="error">{t('rf.ota_stopped')}</p></li>
    {/if}

    <!-- A failed or stopped update stays offered: starting it again resumes the transfer. -->
    {#if offer === 'available'}
      <ListRow
        title={t('rf.update_available')}
        subtitle={mayRunHubBuild(slot, hubVersion)
          ? t('rf.update_same_build', { version: slot.sw_version ?? '' })
          : undefined}
      >
        {#snippet trailing()}
          <Button size="small" disabled={updateLocked || locked} onclick={() => onaction('update')}>
            {t('rf.update')}
          </Button>
        {/snippet}
      </ListRow>
    {:else if offer === 'usb'}
      <ListRow title={t('rf.update_usb')} />
    {:else if offer === 'kernel6'}
      <ListRow title={t('rf.update_kernel6')} />
    {/if}

    {#if kind === 'screen'}
      <ListRow title={t('rf.settings')} href={`#/settings/remotes/${slot.slot}`} chevron />
    {/if}
    {#if isRemote(slot)}
      <ListRow
        title={t('screen.remote_buttons')}
        subtitle={emptyMap ? t('remote_map.no_buttons') : undefined}
        href={`#/settings/remotes/${slot.slot}/buttons`}
        chevron
      />
    {/if}
  {/if}
</ListGroup>

<style>
  .ota {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-3) var(--space-4);
    border-top: 1px solid var(--divider);
    list-style: none;
  }

  .ota p {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .ota p.error {
    color: var(--error);
  }
</style>
