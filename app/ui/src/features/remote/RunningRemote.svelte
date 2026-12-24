<script lang="ts">
  import chevronIcon from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
  import editIcon from '@phosphor-icons/core/assets/regular/pencil-simple.svg?raw';
  import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
  import fixIcon from '@phosphor-icons/core/assets/regular/wrench.svg?raw';
  import type { Snippet } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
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
  import SleepTimerMenu from '../shell/SleepTimerMenu.svelte';
  import ActivityStates from './ActivityStates.svelte';
  import EditRemotes from './EditRemotes.svelte';
  import FixIt from './FixIt.svelte';
  import { activityKeys, readRemoteMaps } from './mapped-keys';
  import RemoteControls from './RemoteControls.svelte';
  import SwitchActivitySheet from './SwitchActivitySheet.svelte';
  import { activityBarWindow, expandedWindow } from './wide-window.svelte';

  /**
   * The running activity's remote (docs/UI_DESIGN.md 7.3): its name, which opens Switch
   * activity, its devices, the sleep timer and Power, then the remote engine for its devices.
   * Under the activity bar, which already shows the running activity, the others, the timer and
   * Power Off, the header is only a heading for screen readers, and Fix it is next to More keys.
   */
  interface Props {
    control: Pick<
      ActivityControl,
      | 'activities'
      | 'currentId'
      | 'startActivity'
      | 'powerOff'
      | 'dismissFailure'
      | 'hub'
      | 'setSleepTimer'
      | 'sleepTimerSupported'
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
    /** From 840 px (section 6.1): the grid of keys beside the block. */
    expanded?: { readonly current: boolean };
    /** Under the activity bar (section 6.2): no header of its own. */
    barred?: { readonly current: boolean };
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
    barred = activityBarWindow(),
    canEdit = false,
  }: Props = $props();

  const chevronPaths = phosphorPaths(chevronIcon);
  const powerPaths = phosphorPaths(powerIcon);
  const editPaths = phosphorPaths(editIcon);
  const fixPaths = phosphorPaths(fixIcon);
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
</script>

<div class="running">
  {#if barred.current}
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
            <Icon paths={activityIconPaths(activity)} />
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
        {#if canFix}{@render fix()}{/if}
        {#if control.sleepTimerSupported}<SleepTimerMenu {control} look="round" />{/if}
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
          <Icon paths={deviceIconPaths(item)} size={20} />{item.name}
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
  {#if canFix && barred.current}{@render fix()}{/if}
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
