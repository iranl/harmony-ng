<script lang="ts">
  import chevronIcon from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
  import editIcon from '@phosphor-icons/core/assets/regular/pencil-simple.svg?raw';
  import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
  import type { Snippet } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import SegmentedTabs from '../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../lib/components/segmented-tabs';
  import Sheet from '../../lib/components/Sheet.svelte';
  import StatusDot from '../../lib/components/StatusDot.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { activityIconPaths } from '../../lib/icons/item-icons';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { ActivityControl } from '../../lib/services/activity-control.svelte';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { HubHttpClient } from '../../lib/services/http';
  import {
    getRemoteLayouts,
    layoutKey,
    type RemoteLayout,
  } from '../../lib/services/remote-layouts';
  import type { Activity, Device } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';
  import { CommandSender } from '../devices/command-sender.svelte';
  import SendStatus from '../devices/SendStatus.svelte';
  import { bluetoothDevice } from './bt-keys';
  import BtInput from './BtInput.svelte';
  import Keypad from './Keypad.svelte';
  import { activityDevices, bindKeys } from './keys';
  import { onScreenKeys } from './layout';
  import LayoutEditor from './LayoutEditor.svelte';
  import { defaultGrid, legacyKeypadCell, type DefaultLayout } from './layout-edit';
  import { isOldActivityDefault } from './legacy-layout';
  import MoreKeys from './MoreKeys.svelte';
  import SwitchActivitySheet from './SwitchActivitySheet.svelte';
  import { wideWindow } from './wide-window.svelte';

  /**
   * The running activity's remote (docs/UI_DESIGN.md 7.3): its name, which opens Switch
   * activity, its devices and Power; the modes its devices allow; the keypad and the status
   * line; More keys in a sheet, or beside the keypad on a wide window.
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
    /** Editing the on-screen buttons is for admins: the Hub keeps the layouts (API.md 11.5). */
    canEdit?: boolean;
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
    canEdit = false,
  }: Props = $props();

  const chevronPaths = phosphorPaths(chevronIcon);
  const powerPaths = phosphorPaths(powerIcon);
  const editPaths = phosphorPaths(editIcon);
  const uid = $props.id();

  const devices = $derived(activityDevices(activity, inventory));
  const bindings = $derived(bindKeys(devices));
  type Mode = 'buttons' | 'keyboard' | 'touchpad';
  // Keyboard and touchpad go to the activity's Bluetooth device (UI_INVENTORY 3.05).
  const btDevice = $derived(bluetoothDevice(devices));
  const modes = $derived<Mode[]>(btDevice ? ['buttons', 'keyboard', 'touchpad'] : ['buttons']);
  let chosenMode = $state<Mode>('buttons');
  const mode = $derived(modes.includes(chosenMode) ? chosenMode : 'buttons');
  const MODE_LABELS = {
    buttons: 'remote.mode_buttons',
    keyboard: 'remote.mode_keyboard',
    touchpad: 'remote.mode_touchpad',
  } as const;

  let layout = $state<RemoteLayout | undefined>();
  let layoutError = $state<string | null>(null);
  // The legacy default's keys of the keypad stay in a saved grid for the legacy remotes, unlisted.
  const layoutDefault = $derived<DefaultLayout>({
    grid: () => defaultGrid(devices, bindings),
    isDefault: (grid) => isOldActivityDefault(grid, inventory),
    keypadCell: legacyKeypadCell(devices, inventory),
  });
  const onScreen = $derived(onScreenKeys(layout, inventory, bindings, layoutDefault.keypadCell));

  /**
   * The activity's saved buttons. The shell mounts this remote again for another activity, so
   * one read serves it; until it answers, and if it fails, More keys has the default ones.
   */
  async function loadLayout(): Promise<void> {
    layoutError = null;
    try {
      const layouts = await getRemoteLayouts(http);
      layout = layouts.layouts?.[layoutKey('activity', activity.id)];
    } catch (error) {
      layoutError = errorMessage(error);
    }
  }
  void loadLayout();

  let editing = $state(false);
  let preview = $state<string | null>(null);
  let switchOpen = $state(false);
  let moreOpen = $state(false);
</script>

<div class="running">
  <header class="head">
    <div class="titles">
      <h1 class="title" tabindex="-1">
        <button
          type="button"
          class="switch"
          disabled={editing}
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
    {#if canEdit}
      <IconButton
        aria-label={t('remote_edit.open')}
        icon={editGlyph}
        disabled={editing}
        onclick={() => (editing = true)}
      />
    {/if}
    <IconButton
      class="power"
      aria-label={t('terms.turn_off')}
      icon={powerGlyph}
      disabled={editing}
      onclick={() => void control.powerOff()}
    />
  </header>

  {@render notice?.()}

  {#if editing}
    <LayoutEditor
      scope="activity"
      id={activity.id}
      {devices}
      {inventory}
      {bindings}
      fallback={layoutDefault}
      {http}
      onsaved={(saved) => (layout = saved)}
      onclose={() => (editing = false)}
    />
  {:else}
    {#if modes.length > 1}
      <SegmentedTabs
        id="remote-mode"
        label={t('remote.modes')}
        segments={modes.map((id) => ({ id, label: t(MODE_LABELS[id]) }))}
        selected={mode}
        onselect={(id) => (chosenMode = id as Mode)}
        panelId={(id) => `remote-mode-${id}`}
      />
    {/if}

    <div
      class="body"
      class:wide={wide.current && mode === 'buttons'}
      role={modes.length > 1 ? 'tabpanel' : undefined}
      id={`remote-mode-${mode}`}
      aria-labelledby={modes.length > 1 ? segmentTabId('remote-mode', mode) : undefined}
    >
      {#if mode === 'buttons'}
        <div class="keypad-column">
          <Keypad
            {bindings}
            {sender}
            onmore={wide.current ? undefined : () => (moreOpen = true)}
            onpreview={(text) => (preview = text)}
          />
          <SendStatus {sender} {preview} />
        </div>
        {#if wide.current}
          <aside class="panel" aria-labelledby={`${uid}-more`}>
            <h2 id={`${uid}-more`}>{t('remote.more_keys')}</h2>
            {@render more()}
          </aside>
        {/if}
      {:else if btDevice}
        <BtInput {mode} device={btDevice} {sender} />
      {/if}
    </div>
  {/if}
</div>

{#if !wide.current}
  <Sheet
    open={moreOpen}
    title={t('remote.more_keys')}
    closeLabel={t('actions.close')}
    onclose={() => (moreOpen = false)}
  >
    {@render more()}
  </Sheet>
{/if}

<SwitchActivitySheet
  open={switchOpen}
  {control}
  {devicesLine}
  onclose={() => (switchOpen = false)}
/>

{#snippet more()}
  {#if layoutError}
    <Banner
      tone="warning"
      message={t('remote.layout_failed', { error: layoutError })}
      action={{ label: t('actions.retry'), onclick: () => void loadLayout() }}
    />
  {/if}
  <MoreKeys {bindings} {onScreen} {devices} {sender} onpreview={(text) => (preview = text)} />
{/snippet}

{#snippet powerGlyph()}<Icon paths={powerPaths} />{/snippet}
{#snippet editGlyph()}<Icon paths={editPaths} />{/snippet}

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

  .body {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
  }

  .body.wide {
    flex-direction: row;
    align-items: flex-start;
  }

  .keypad-column {
    display: flex;
    flex: 1 1 0;
    flex-direction: column;
    gap: var(--space-3);
    min-width: 0;
  }

  .keypad-column > :global(.status) {
    text-align: center;
  }

  .panel {
    display: flex;
    flex: 1 1 0;
    flex-direction: column;
    gap: var(--space-4);
    max-width: 440px;
    min-width: 0;
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .panel h2 {
    margin: 0;
    font-size: var(--size-sheet-title);
    font-weight: 500;
  }
</style>
