<script lang="ts">
  import hubIcon from '@phosphor-icons/core/assets/regular/wifi-slash.svg?raw';
  import Button from '../../lib/components/Button.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ItemIcon from '../../lib/components/ItemIcon.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths } from '../../lib/icons/item-icons';
  import { fillPattern } from '../../lib/router/match';
  import EquipmentArt from '../devices/EquipmentArt.svelte';
  import { equipmentKind } from '../devices/equipment-panel';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import {
    getActivityControl,
    type ActivityControl,
  } from '../../lib/services/activity-control.svelte';
  import { appHubHttp, appHubs, appInventory, appSession } from '../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import { servedByHub } from '../../lib/services/platform';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import type { Activity } from '../../lib/services/types';
  import { shownDevices } from '../devices/devices';
  import InventoryGate from '../devices/InventoryGate.svelte';
  import EditRemotes from './EditRemotes.svelte';
  import FailureCard from './FailureCard.svelte';
  import { transitionTitle } from './transition';
  import RunningRemote from './RunningRemote.svelte';
  import TransitionCard from './TransitionCard.svelte';
  import { activityBarWindow } from './wide-window.svelte';

  interface Props {
    control?: ActivityControl;
    hub?: Pick<HubStore, 'connection' | 'snapshot' | 'activityState' | 'deviceStates'> &
      Partial<Pick<HubStore, 'rfStatus'>>;
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'device' | 'follow' | 'load'>;
    /**
     * Creating an activity, editing its remote and fixing a failed start are for
     * admins (docs/API.md 11.5). The role can arrive after the screen opens.
     */
    session?: Pick<SessionStore, 'role'>;
    /** No Hub to talk to: a wrapped app before the user added one (docs/UI_DESIGN.md 7.7). */
    noHub?: boolean;
    /** The running remote reads its layout and sends its keys with it. */
    http?: Pick<HubHttpClient, 'get' | 'post'>;
  }

  let {
    control = getActivityControl(),
    hub = getHub(),
    inventory = appInventory(),
    session = appSession(),
    noHub = !servedByHub() && appHubs().activeId === null,
    http = appHubHttp,
  }: Props = $props();

  const isAdmin = $derived(session.role === 'admin');
  const barred = activityBarWindow();
  const uid = $props.id();
  const noHubPaths = phosphorPaths(hubIcon);

  // The devices line of each activity; read again when the devices change on the Hub. The screen
  // follows the inventory it opened with: the shell never passes another one. With no Hub there
  // is nothing to read, and the bundle's own origin would answer with an error.
  // svelte-ignore state_referenced_locally
  if (!noHub) inventory.follow();

  function devicesLine(activity: Activity): string | undefined {
    const names = activity.deviceIds.flatMap((id) => inventory.device(id)?.name ?? []);
    return names.length > 0 ? names.join(', ') : undefined;
  }
</script>

{#if noHub}
  <ScreenTitle title={t('nav.remote')} />
  <EmptyState message={t('remote.no_hub')} action={manageHubs}>
    {#snippet icon()}<Icon paths={noHubPaths} />{/snippet}
  </EmptyState>
{:else if control.activities === null}
  <ScreenTitle title={t('nav.remote')} />
  {#if control.hub.connection === 'unreachable'}
    <p class="note">{t('remote.unreachable')}</p>
  {:else if control.loadError !== null}
    <!-- The Hub answers but its list could not be read: the socket will not bring it. -->
    <p class="note" role="alert">{t('remote.load_failed', { error: control.loadError })}</p>
    <div>
      <Button variant="tonal" onclick={() => void control.load()}>{t('actions.retry')}</Button>
    </div>
  {:else}
    <p class="note" role="status">{t('app.loading')}</p>
  {/if}
{:else if control.transitioning}
  <div class="state">
    <ScreenTitle title={transitionTitle(control)} />
    <TransitionCard {control} detailed />
  </div>
{:else if control.phase === 'running'}
  {@const running = control.running}
  {#if running}
    <InventoryGate {inventory}>
      <!-- Another activity gets a remote of its own: its keys, its layout, its send log. -->
      {#key running.id}
        <RunningRemote
          {control}
          activity={running}
          inventory={inventory.devices ?? []}
          {devicesLine}
          {hub}
          notice={failure}
          {http}
          canEdit={isAdmin}
        />
      {/key}
    </InventoryGate>
  {:else}
    <!-- An activity the list does not have yet (created elsewhere, read again on its way). -->
    <div class="state">
      <ScreenTitle
        title={control.currentId ?? ''}
        status="live"
        statusLabel={t('remote.running')}
      />
      {@render failure()}
    </div>
  {/if}
{:else}
  {@const visible = shownDevices(inventory.devices ?? [])}
  {@const unknown = control.phase === 'unknown'}
  <div class="state">
    <ScreenTitle
      title={t(unknown ? 'remote.unknown_title' : 'remote.off_title')}
      subtitle={t(unknown ? 'remote.unknown_subtitle' : 'remote.off_subtitle')}
      action={isAdmin && barred.current ? editRemotes : undefined}
    />
    {@render failure()}
    <!-- An empty Hub offers one step at a time: a device, then an activity (UI_DESIGN.md 7.7). -->
    {#if control.activities.length === 0 && inventory.devices === null && inventory.error === null}
      <!-- Which step comes first is not known until the devices are read. -->
      <p class="note" role="status">{t('app.loading')}</p>
    {:else if control.activities.length === 0 && inventory.devices?.length === 0}
      <EmptyState message={t('remote.no_devices')} action={isAdmin ? addDevice : undefined} />
    {:else if control.activities.length === 0}
      <EmptyState
        message={t('remote.no_activities')}
        action={isAdmin ? createActivity : undefined}
      />
    {:else}
      <!-- role: Safari drops the list, and its name, from a list without markers. -->
      <ul class="tiles" role="list" aria-label={t('nav.activities')}>
        {#each control.activities as activity (activity.id)}
          <li>
            <button
              type="button"
              disabled={unknown}
              onclick={() => void control.startActivity(activity.id)}
            >
              <IconTile>
                {#snippet icon()}
                  <ItemIcon icon={activity.icon} paths={activityIconPaths(activity)} />
                {/snippet}
              </IconTile>
              <strong>{activity.name}</strong>
            </button>
          </li>
        {/each}
      </ul>
    {/if}

    {#if visible.length}
      <section>
        <SectionLabel label={t('nav.devices')} id={`${uid}-devices`} />
        <ul class="equipment" aria-labelledby={`${uid}-devices`}>
          {#each visible as device (device.id)}
            <li>
              <a href={'#' + fillPattern('/devices/:id', { id: device.id })}>
                <div class="mini"><EquipmentArt kind={equipmentKind(device)} /></div>
                <div>
                  <strong>{device.name}</strong>
                  {#if device.manufacturer || device.model}
                    <small>{[device.manufacturer, device.model].filter(Boolean).join(' ')}</small>
                  {/if}
                </div>
              </a>
            </li>
          {/each}
        </ul>
      </section>
    {/if}
    <!-- A phone has it after the devices, as on a running activity. -->
    {#if isAdmin && !barred.current}<EditRemotes status={hub.rfStatus} />{/if}
  </div>
{/if}

<!-- A failed power off shows on the off screen, a failed start on the running one. -->
{#snippet failure()}
  {#if control.failure}
    <FailureCard {control} failure={control.failure} canRepair={isAdmin} />
  {/if}
{/snippet}

{#snippet editRemotes()}<EditRemotes status={hub.rfStatus} iconOnly />{/snippet}

{#snippet manageHubs()}
  <Button href="#/settings/hubs">{t('remote.manage_hubs')}</Button>
{/snippet}

{#snippet addDevice()}
  <Button href="#/devices">{t('remote.add_first_device')}</Button>
{/snippet}

{#snippet createActivity()}
  <Button href="#/activities">{t('remote.create_activity')}</Button>
{/snippet}

<style>
  .equipment {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(min(100%, 17rem), 1fr));
    gap: 12px;
    list-style: none;
    padding: 0;
    margin: 0;
  }
  .equipment a {
    display: flex;
    height: 100%;
    align-items: center;
    gap: 14px;
    padding: 14px;
    border-radius: var(--radius-card);
    background: var(--card);
    border: 1px solid var(--divider);
    text-decoration: none;
    color: var(--text);
    overflow-wrap: anywhere;
  }
  .equipment a:hover {
    border-color: var(--primary);
  }
  .equipment a:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }
  .equipment strong {
    font-size: 1rem;
    font-weight: 600;
  }
  .equipment small {
    display: block;
    margin-top: 3px;
    color: var(--text-variant);
    font-size: var(--size-label);
  }
  .mini {
    width: 30%;
    max-width: 104px;
    min-width: 64px;
    min-height: 56px;
    flex: none;
    display: grid;
    align-items: center;
    justify-items: center;
    border-radius: 12px;
    padding: 5px;
    background: linear-gradient(140deg, var(--equipment-bg-start), var(--equipment-bg-end));
  }
  @media (min-width: 980px) {
    .equipment a {
      flex-direction: column;
      align-items: stretch;
      gap: 12px;
      padding: 12px 12px 16px;
    }
    .equipment a > div:last-child {
      padding-inline: 5px;
    }
    .mini {
      max-width: none;
      width: 100%;
      height: 108px;
      background:
        radial-gradient(ellipse at 80% -30%, var(--equipment-bg-glow), transparent 68%),
        linear-gradient(135deg, var(--equipment-bg-start), var(--equipment-bg-end));
    }
    .mini :global(svg) {
      max-width: 205px;
    }
  }
  .tiles {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(min(100%, 9rem), 1fr));
    gap: var(--space-3);
    list-style: none;
    padding: 0;
    margin: 0;
  }
  .tiles button {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: var(--space-2);
    width: 100%;
    height: 100%;
    padding: var(--space-4);
    /* Forced colours drop the fill: the border then draws the tile. */
    border: 1px solid transparent;
    border-radius: var(--radius-card);
    background: var(--card);
    color: var(--text);
    font: inherit;
    text-align: start;
    overflow-wrap: anywhere;
    cursor: pointer;
  }
  .tiles button:disabled {
    opacity: 0.55;
    cursor: default;
  }
  .tiles button:focus-visible {
    box-shadow: var(--focus-ring);
  }
  @media (hover: hover) {
    .tiles button:enabled:hover {
      background: var(--key);
    }
  }
  /* The Remote route is wide for the running remote; its grids are on an expanded window only. */
  .state {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
    max-width: var(--page);
    margin-inline: auto;
  }
  @media (min-width: 840px) and (min-height: 480px) {
    .state {
      max-width: none;
    }
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }
</style>
