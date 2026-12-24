<script lang="ts">
  import chevronIcon from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
  import editIcon from '@phosphor-icons/core/assets/regular/pencil-simple.svg?raw';
  import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
  import restartIcon from '@phosphor-icons/core/assets/regular/arrows-clockwise.svg?raw';
  import fixIcon from '@phosphor-icons/core/assets/regular/wrench.svg?raw';
  import type { Snippet } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import ItemIcon from '../../lib/components/ItemIcon.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import StatusDot from '../../lib/components/StatusDot.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths, deviceIconPaths } from '../../lib/icons/item-icons';
  import { fillPattern } from '../../lib/router/match';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { ActivityControl } from '../../lib/services/activity-control.svelte';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import { layoutKey } from '../../lib/services/remote-layouts';
  import type { Activity, Device, RemoteSlotMap } from '../../lib/services/types';
  import { CommandSender } from '../devices/command-sender.svelte';
  import ActivityStates from './ActivityStates.svelte';
  import EditRemotes from './EditRemotes.svelte';
  import FixIt from './FixIt.svelte';
  import { activityKeys, readRemoteMaps } from './mapped-keys';
  import RemoteControls from './RemoteControls.svelte';
  import SwitchActivitySheet from './SwitchActivitySheet.svelte';
  import { expandedWindow } from './wide-window.svelte';

  /**
   * The running activity's remote (docs/UI_DESIGN.md 7.3): its name, which opens Switch
   * activity, its devices and Power, then the remote engine for its devices. On an Expanded
   * window the activity bar above already shows the running activity, the others and Power Off:
   * the header is then only a heading for screen readers, and Fix it goes next to More keys.
   */
  interface Props {
    control: Pick<
      ActivityControl,
      'activities' | 'currentId' | 'startActivity' | 'powerOff' | 'dismissFailure' | 'restart'
    >;
    activity: Activity;
    /** Every device of the Hub: an on-screen button may send to one outside the activity. */
    inventory: readonly Device[];
    devicesLine: (activity: Activity) => string | undefined;
    /** The devices' live state, and whether the Hub has the single fixes of Fix it. */
    hub: Pick<HubStore, 'connection' | 'snapshot' | 'activityState' | 'deviceStates'> &
      Partial<Pick<HubStore, 'rfStatus'>>;
    /** Shown under the header: a start whose steps failed. */
    notice?: Snippet;
    /** Reads the activity's layout; the keys send with it too. */
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    sender?: CommandSender;
    /**
     * From 840 px (section 6.1): no header of its own, as the activity bar has it, and the grid of
     * keys beside the block.
     */
    expanded?: { readonly current: boolean };
    /**
     * Editing the remote and sending the whole start sequence again are for admins (API.md 11.5).
     */
    canEdit?: boolean;
  }

  let {
    control,
    activity,
    inventory,
    devicesLine,
    hub,
    notice,
    http = appHubHttp,
    sender = new CommandSender(http),
    expanded = expandedWindow(),
    canEdit = false,
  }: Props = $props();

  const chevronPaths = phosphorPaths(chevronIcon);
  const powerPaths = phosphorPaths(powerIcon);
  const editPaths = phosphorPaths(editIcon);
  const fixPaths = phosphorPaths(fixIcon);
  const restartPaths = phosphorPaths(restartIcon);
  const uid = $props.id();

  // The paired remotes' maps, read once: the activity's keys follow its Buttons step (section
  // 7.4) over the devices' guess, which is all there is when they cannot be read.
  let maps = $state.raw<readonly RemoteSlotMap[] | null>(null);
  async function loadMaps(): Promise<void> {
    maps = await readRemoteMaps(http);
  }
  void loadMaps();
  const keys = $derived(activityKeys(activity, inventory, maps ?? []));
  const visibleDevices = $derived(keys.own.filter((d) => !d.hideInDevicesTab));
  let switchOpen = $state(false);
  let fixOpen = $state(false);
  const canFix = $derived(hub.snapshot?.hub.capabilities.includes('activity_help_fix') ?? false);
  // Restart: the activity's start sequence again, without its stop (docs/API.md 4.3b). Starting
  // and stopping are for every role, and so is this.
  const canRestart = $derived(hub.snapshot?.hub.capabilities.includes('activity_restart') ?? false);
  let restartOpen = $state(false);

  async function confirmRestart(): Promise<void> {
    restartOpen = false;
    await control.restart(activity.id);
  }
</script>

<div class="running">
  {#if expanded.current}
    <h1 class="unseen" tabindex="-1">{activity.name}</h1>
  {:else}
    <header class="head">
      <div class="titles">
        <h1 class="title" tabindex="-1">
          <button
            type="button"
            class="switch"
            aria-haspopup="dialog"
            aria-describedby={`${uid}-switch`}
            onclick={() => (switchOpen = true)}
          >
            <ItemIcon icon={activity.icon} paths={activityIconPaths(activity)} />
            <span>{activity.name}</span>
            <Icon paths={chevronPaths} size={20} />
          </button>
        </h1>
        <!-- Read as the button's description only, not as text of its own. -->
        <span id={`${uid}-switch`} hidden>{t('remote.switch_activity')}</span>
        <p class="devices">
          <StatusDot tone="live" label={devicesLine(activity) ?? t('remote.running')} />
        </p>
      </div>
      <div class="actions">
        {#if canRestart}{@render restart()}{/if}
        {#if canFix}{@render fix()}{/if}
        <IconButton
          class="power"
          aria-label={t('terms.turn_off')}
          icon={powerGlyph}
          onclick={() => void control.powerOff()}
        />
      </div>
    </header>
  {/if}

  {@render notice?.()}

  <ActivityStates devices={keys.own} {hub} />
  <RemoteControls
    devices={keys.own}
    buttonDevices={inventory}
    layoutKey={layoutKey('activity', activity.id)}
    keypadCell={keys.keypadCell}
    bindings={keys.bindings}
    bound={maps !== null}
    numberDevice={keys.mapped.numberDevice}
    {http}
    {sender}
    wide={expanded}
    {moreActions}
  />
  {#if visibleDevices.length}
    <div class="access" role="group" aria-label={t('nav.devices')}>
      {#each visibleDevices as item (item.id)}
        <a href={'#' + fillPattern('/devices/:id', { id: item.id })}>
          <ItemIcon icon={item.icon} paths={deviceIconPaths(item)} size={20} />{item.name}
        </a>
      {/each}
    </div>
  {/if}
  {#if !expanded.current}{@render editRemotes()}{/if}
</div>

<SwitchActivitySheet
  open={switchOpen}
  {control}
  {devicesLine}
  onclose={() => (switchOpen = false)}
/>

<Sheet
  open={fixOpen}
  title={t('fix_it.title')}
  closeLabel={t('actions.close')}
  onclose={() => (fixOpen = false)}
>
  <FixIt activityId={activity.id} {control} {hub} {http} canResend={canEdit} />
</Sheet>

<Dialog
  open={restartOpen}
  title={t('activity.restart_title', { name: activity.name })}
  message={t('activity.restart_message')}
  confirmLabel={t('activity.restart')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void confirmRestart()}
  oncancel={() => (restartOpen = false)}
/>

{#snippet moreActions()}
  {#if expanded.current}{@render editRemotes()}{/if}
  {#if canEdit}
    <Button
      variant="tonal"
      size="small"
      href={'#' + fillPattern('/remote/edit/:id', { id: activity.id })}
    >
      <Icon paths={editPaths} size={20} />{t('remote_edit.title')}
    </Button>
  {/if}
  {#if canRestart && expanded.current}{@render restart()}{/if}
  {#if canFix && expanded.current}{@render fix()}{/if}
{/snippet}

{#snippet restart()}
  <IconButton
    aria-label={t('activity.restart')}
    title={t('activity.restart')}
    aria-haspopup="dialog"
    icon={restartGlyph}
    onclick={() => (restartOpen = true)}
  />
{/snippet}

{#snippet editRemotes()}
  {#if canEdit}<EditRemotes status={hub.rfStatus} activityId={activity.id} />{/if}
{/snippet}

{#snippet fix()}
  <IconButton
    aria-label={t('terms.fix_it')}
    title={t('terms.fix_it')}
    aria-haspopup="dialog"
    icon={fixGlyph}
    onclick={() => (fixOpen = true)}
  />
{/snippet}

{#snippet powerGlyph()}<Icon paths={powerPaths} />{/snippet}
{#snippet fixGlyph()}<Icon paths={fixPaths} />{/snippet}
{#snippet restartGlyph()}<Icon paths={restartPaths} />{/snippet}

<style>
  .access {
    display: flex;
    gap: 8px;
    flex-wrap: wrap;
  }
  .access a {
    display: flex;
    gap: 8px;
    align-items: center;
    justify-content: center;
    min-height: var(--touch-min);
    padding: 8px 12px;
    border-radius: var(--radius-key);
    background: var(--card);
    border: 1px solid var(--divider);
    font-size: var(--size-label);
    text-decoration: none;
    overflow-wrap: anywhere;
    color: var(--primary);
    flex: 1 1 auto;
  }
  .access a:hover {
    border-color: var(--primary);
  }
  .access a:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }
  .running {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .head {
    display: flex;
    align-items: flex-start;
    justify-content: space-between;
    gap: var(--space-2);
  }

  .titles {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    min-width: 0;
  }

  /* Out of sight, still the page's heading: it takes the focus when the screen opens. */
  .unseen {
    position: absolute;
    width: 1px;
    height: 1px;
    margin: 0;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }

  .title {
    margin: 0;
    font-size: var(--size-remote-title);
    font-weight: 500;
  }

  .title:focus {
    outline: none;
  }

  .switch {
    display: inline-flex;
    align-items: center;
    gap: var(--space-2);
    max-width: 100%;
    margin: 0;
    padding: 0;
    border: 0;
    border-radius: var(--radius-chip);
    background: none;
    color: var(--text);
    font: inherit;
    text-align: start;
    cursor: pointer;
  }

  .switch span {
    overflow-wrap: anywhere;
  }

  .switch:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  .devices {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .actions {
    display: flex;
    flex: none;
    gap: var(--space-1);
  }

  .head :global(.icon-button.power) {
    background: var(--power-container);
    color: var(--on-power-container);
  }
</style>
