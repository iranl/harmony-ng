<script lang="ts">
  import chevronIcon from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
  import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
  import type { Snippet } from 'svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import StatusDot from '../../lib/components/StatusDot.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths } from '../../lib/icons/item-icons';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { ActivityControl } from '../../lib/services/activity-control.svelte';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { HubHttpClient } from '../../lib/services/http';
  import { layoutKey } from '../../lib/services/remote-layouts';
  import type { Activity, Device } from '../../lib/services/types';
  import { CommandSender } from '../devices/command-sender.svelte';
  import { activityDevices } from './keys';
  import RemoteControls from './RemoteControls.svelte';
  import SwitchActivitySheet from './SwitchActivitySheet.svelte';
  import { wideWindow } from './wide-window.svelte';

  /**
   * The running activity's remote (docs/UI_DESIGN.md 7.3): its name, which opens Switch
   * activity, its devices and Power, then the remote engine for its devices.
   */
  interface Props {
    control: Pick<ActivityControl, 'activities' | 'currentId' | 'startActivity' | 'powerOff'>;
    activity: Activity;
    /** Every device of the Hub: an on-screen button may send to one outside the activity. */
    inventory: readonly Device[];
    devicesLine: (activity: Activity) => string | undefined;
    /** Shown under the header: a start whose steps failed. */
    notice?: Snippet;
    /** Reads the activity's layout; the keys send with it too. */
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    sender?: CommandSender;
    /** More keys beside the keypad, from 1100 px (section 6.1). */
    wide?: { readonly current: boolean };
  }

  let {
    control,
    activity,
    inventory,
    devicesLine,
    notice,
    http = appHubHttp,
    sender = new CommandSender(http),
    wide = wideWindow(),
  }: Props = $props();

  const chevronPaths = phosphorPaths(chevronIcon);
  const powerPaths = phosphorPaths(powerIcon);
  const uid = $props.id();

  const devices = $derived(activityDevices(activity, inventory));
  let switchOpen = $state(false);
</script>

<div class="running">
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
    <IconButton
      class="power"
      aria-label={t('terms.turn_off')}
      icon={powerGlyph}
      onclick={() => void control.powerOff()}
    />
  </header>

  {@render notice?.()}

  <RemoteControls
    {devices}
    buttonDevices={inventory}
    layoutKey={layoutKey('activity', activity.id)}
    {http}
    {sender}
    {wide}
  />
</div>

<SwitchActivitySheet
  open={switchOpen}
  {control}
  {devicesLine}
  onclose={() => (switchOpen = false)}
/>

{#snippet powerGlyph()}<Icon paths={powerPaths} />{/snippet}

<style>
  .running {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .head {
    display: flex;
    align-items: flex-start;
    justify-content: space-between;
    gap: var(--space-4);
  }

  .titles {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    min-width: 0;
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

  .head :global(.icon-button.power) {
    flex: 0 0 auto;
    background: var(--power-container);
    color: var(--on-power-container);
  }
</style>
