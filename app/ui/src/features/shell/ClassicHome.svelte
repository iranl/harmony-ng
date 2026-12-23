<script lang="ts">
  import menu from '@phosphor-icons/core/assets/regular/list.svg?raw';
  import power from '@phosphor-icons/core/assets/regular/power.svg?raw';
  import wifi from '@phosphor-icons/core/assets/regular/wifi-high.svg?raw';
  import offline from '@phosphor-icons/core/assets/regular/wifi-slash.svg?raw';
  import arrow from '@phosphor-icons/core/assets/regular/caret-right.svg?raw';
  import Button from '../../lib/components/Button.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import { getScreenStatus } from '../../lib/components/screen-status';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths, deviceIconPaths } from '../../lib/icons/item-icons';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { fillPattern } from '../../lib/router/match';
  import { getRouter } from '../../lib/router/router.svelte';
  import { getActivityControl } from '../../lib/services/activity-control.svelte';
  import { appInventory } from '../../lib/services/app-hub';
  import InventoryGate from '../devices/InventoryGate.svelte';
  import { shownDevices } from '../devices/devices';
  import SleepTimerMenu from './SleepTimerMenu.svelte';

  let {
    name,
    devices,
    canEdit,
    pending,
    manage,
  }: {
    name: string;
    devices: boolean;
    canEdit: boolean;
    pending: boolean;
    manage: () => void;
  } = $props();

  const router = getRouter();
  const control = getActivityControl();
  const status = getScreenStatus();
  const inventory = appInventory();
  inventory.follow();
  const visible = $derived(shownDevices(inventory.devices ?? []));
  const locked = $derived(control.transitioning || control.phase === 'unknown');
  let menuOpen = $state(false);

  function openActivity(id: string) {
    if (locked) return;
    if (control.running?.id !== id) void control.startActivity(id);
    void router.navigate('/remote');
  }

  let start: Touch | undefined;
  function swipe(event: TouchEvent) {
    const end = event.changedTouches[0];
    if (!start || !end) return;
    const dx = end.clientX - start.clientX;
    const dy = end.clientY - start.clientY;
    start = undefined;
    if (Math.abs(dx) > Math.max(60, 2 * Math.abs(dy)) && (devices ? dx > 0 : dx < 0))
      void router.navigate(devices ? '/activities' : '/devices', { replace: true });
  }
</script>

<header>
  <IconButton
    variant="ghost"
    aria-label={pending
      ? `${t('remote.key_menu')} · ${t('rf.pending_details')}`
      : t('remote.key_menu')}
    aria-haspopup="dialog"
    onclick={() => (menuOpen = true)}
  >
    {#snippet icon()}
      <span class="menu-icon">
        <Icon paths={phosphorPaths(menu)} />
        {#if pending}<span class="sync-dot" aria-hidden="true"></span>{/if}
      </span>
    {/snippet}
  </IconButton>
  <h1 tabindex="-1">{name}</h1>
  <IconButton
    variant="ghost"
    aria-label={status()?.label ?? t('settings.hubs')}
    onclick={() => void router.navigate('/settings/hubs')}
  >
    {#snippet icon()}<Icon
        paths={phosphorPaths(status()?.tone === 'live' ? wifi : offline)}
      />{/snippet}
  </IconButton>
</header>

<Sheet
  open={menuOpen}
  title={t('remote.key_menu')}
  closeLabel={t('actions.close')}
  onclose={() => (menuOpen = false)}
>
  <div class="options">
    <Button variant="text" href="#/remote">{t('nav.open_remote')}</Button>
    {#if control.running && control.sleepTimerSupported}<SleepTimerMenu {control} />{/if}
    <Button variant="text" href="#/settings/hubs">{t('remote.manage_hubs')}</Button>
    <Button variant="text" href="#/settings">
      {t('nav.settings')}{#if pending}
        · {t('rf.pending_details')}{/if}
    </Button>
    <Button variant="text" href="#/settings/app">{t('settings.app')}</Button>
  </div>
</Sheet>

<nav aria-label={t('nav.primary')}>
  <a href="#/activities" aria-current={!devices ? 'page' : undefined}>{t('nav.activities')}</a>
  <a href="#/devices" aria-current={devices ? 'page' : undefined}>{t('nav.devices')}</a>
</nav>

<section
  aria-label={devices ? t('nav.devices') : t('nav.activities')}
  ontouchstart={(event) => (start = event.touches.length === 1 ? event.touches[0] : undefined)}
  ontouchend={swipe}
  ontouchcancel={() => (start = undefined)}
>
  {#if devices}
    <InventoryGate {inventory}>
      {#each visible as device (device.id)}
        <a class="row" href={'#' + fillPattern('/devices/:id', { id: device.id })}>
          {@render tile(deviceIconPaths(device))}
          <span>{device.name}</span><Icon paths={phosphorPaths(arrow)} size={20} />
        </a>
      {:else}<p>
          {t(inventory.devices?.length === 0 ? 'devices.none' : 'devices.all_hidden')}
        </p>{/each}
    </InventoryGate>
  {:else if control.activities === null}
    {#if control.loadError}
      <p role="alert">{t('activities.load_failed')}</p>
      <Button onclick={() => void control.load()}>{t('actions.retry')}</Button>
    {:else}<p role="status">{t('app.loading')}</p>{/if}
  {:else}
    {#each control.activities as activity (activity.id)}
      {@const active = control.running?.id === activity.id}
      <div class="row" class:active>
        {#if active}
          <button
            class="off"
            aria-label={t('terms.turn_off') + ' ' + activity.name}
            disabled={locked}
            onclick={() => void control.powerOff()}
          >
            {@render tile(phosphorPaths(power))}
          </button>
        {/if}
        <button class="open" disabled={locked} onclick={() => openActivity(activity.id)}>
          {#if !active}{@render tile(activityIconPaths(activity))}{/if}
          <span>
            {activity.name}{#if active}<small>{t('activities.running')}</small>{/if}
          </span>
          <Icon paths={phosphorPaths(arrow)} size={20} />
        </button>
      </div>
    {:else}<p>{t('activities.empty')}</p>{/each}
  {/if}
</section>

{#if devices || canEdit}
  <div class="manage">
    <Button variant="text" onclick={manage}>
      {t(devices ? 'nav.device_tools' : 'nav.edit_activities')}
    </Button>
  </div>
{/if}

{#snippet tile(paths: readonly string[])}
  <span class="tile"><Icon {paths} /></span>
{/snippet}

<style>
  header,
  nav,
  .row,
  .open,
  .manage {
    display: flex;
    align-items: center;
  }
  header,
  .manage {
    justify-content: center;
  }
  header {
    margin-bottom: var(--space-3);
  }
  h1 {
    margin: 0;
    text-align: center;
    font-size: var(--size-card-title);
  }
  h1,
  .row span:not(.tile),
  .open,
  nav a {
    flex: 1;
    min-width: 0;
    overflow-wrap: anywhere;
  }
  .menu-icon {
    display: flex;
    position: relative;
    width: 100%;
    height: 100%;
  }
  .sync-dot {
    position: absolute;
    top: -2px;
    inset-inline-end: -3px;
    width: 10px;
    height: 10px;
    border-radius: 50%;
    background: var(--warning);
    box-shadow: 0 0 0 2px var(--canvas);
  }
  .options {
    display: grid;
    justify-items: start;
    gap: var(--space-2);
  }
  nav {
    padding: var(--space-1);
    border-radius: var(--radius-card);
    background: var(--key);
    margin-bottom: var(--space-2);
  }
  a,
  button {
    font: inherit;
    color: inherit;
    text-decoration: none;
  }
  nav a {
    display: grid;
    place-items: center;
    min-height: var(--touch-min);
    font-weight: 600;
    border-radius: var(--radius-key);
  }
  nav a[aria-current],
  .active .tile {
    color: var(--on-primary);
    background: var(--primary);
  }
  section {
    touch-action: pan-y;
  }
  button {
    text-align: start;
    cursor: pointer;
    padding: 0;
    border: 0;
    background: transparent;
  }
  button:disabled {
    cursor: default;
    opacity: 0.6;
  }
  .row,
  .open {
    min-height: clamp(56px, 8svh, 72px);
    font-size: var(--size-row);
    font-weight: 600;
  }
  .row {
    padding: var(--space-1) var(--space-2);
    border-bottom: 1px solid var(--divider);
  }
  .row.active {
    background: var(--running);
    border-radius: var(--radius-card);
    border: 1px solid var(--primary);
  }
  .off {
    align-self: stretch;
  }
  .tile {
    display: grid;
    place-items: center;
    width: var(--touch-min);
    height: var(--touch-min);
    border-radius: var(--radius-key);
    margin-inline-end: var(--space-3);
    color: var(--primary);
    background: color-mix(in srgb, currentColor 13%, transparent);
  }
  .row:nth-child(3n + 2) .tile {
    color: var(--live);
  }
  .row:nth-child(3n) .tile {
    color: var(--key-blue);
  }
  .row.active .tile {
    color: var(--on-primary);
  }
  small {
    display: block;
    color: var(--primary);
    margin-top: var(--space-1);
  }

  :global([data-theme='signature-glass']) .row {
    margin-bottom: var(--space-2);
    border: 0;
    border-radius: var(--radius-card);
    background: var(--glass-row);
    box-shadow: var(--glass-shadow);
  }
  :global([data-theme='signature-glass']) .row.active {
    background: var(--glass-active);
    box-shadow: var(--glass-active-shadow);
  }
  :global([data-theme='signature-glass']) .row .tile {
    background: transparent;
    color: var(--glass-icon);
  }
  :global([data-theme='signature-glass']) .row.active .tile {
    background: var(--glass-active-icon);
    color: var(--primary);
  }
</style>
