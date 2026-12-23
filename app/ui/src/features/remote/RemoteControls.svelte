<script lang="ts">
  import type { Snippet } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import SegmentedTabs from '../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../lib/components/segmented-tabs';
  import Sheet from '../../lib/components/Sheet.svelte';
  import { initRemoteLayout } from '../../lib/design/remote-layout.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import {
    getRemoteLayouts,
    type LayoutButton,
    type RemoteLayout,
  } from '../../lib/services/remote-layouts';
  import type { Device } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import SendStatus from '../devices/SendStatus.svelte';
  import { bluetoothDevice } from './bt-keys';
  import BtInput from './BtInput.svelte';
  import Keypad from './Keypad.svelte';
  import { bindKeys, type KeyBindings } from './keys';
  import { onScreenKeys, withSavedKeys } from './layout';
  import MoreKeys from './MoreKeys.svelte';

  /**
   * The remote engine (docs/UI_DESIGN.md 7.3): the modes its devices allow, the keypad and the
   * status line, More keys in a sheet or beside the keypad on a wide window. A running activity's
   * remote shows it for the activity's devices, a device page (7.5) for the device alone.
   */
  interface Props {
    /** The devices the keys send to. */
    devices: readonly Device[];
    /** The devices a saved on-screen button may send to. */
    buttonDevices: readonly Device[];
    /** The saved layout's key (`layoutKey`): its buttons are the on-screen ones. */
    layoutKey: string;
    http: Pick<HubHttpClient, 'get'>;
    sender: CommandSender;
    /** More keys beside the keypad, from 1100 px (section 6.1). */
    wide: { readonly current: boolean };
    /**
     * A key of the keypad that a default layout left in its slot: not an on-screen button. Given
     * for a layout that is the whole remote, whose keys a saved grid can change (savedKeypadKeys()).
     */
    keypadCell?: (button: LayoutButton, slot: number) => boolean;
    /** The keys before the saved layout's: the devices' guess when left out. */
    bindings?: KeyBindings;
    /** The number pad's device until another is picked, by id. */
    numberDevice?: string | null;
    /** Buttons next to More keys, on an Expanded window: beside its key, or in its panel. */
    moreActions?: Snippet;
  }

  let {
    devices,
    buttonDevices,
    layoutKey,
    http,
    sender,
    wide,
    keypadCell,
    bindings: given,
    numberDevice,
    moreActions,
  }: Props = $props();

  const uid = $props.id();
  type Mode = 'buttons' | 'keyboard' | 'touchpad';
  // Keyboard and touchpad go to the Bluetooth device (UI_INVENTORY 3.05).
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
  const controlLayout = initRemoteLayout();
  const split = $derived(controlLayout.preference === 'split');
  // A key saved in the layout comes before the given ones (docs/UI_DESIGN.md 7.3).
  const bindings = $derived(
    withSavedKeys(given ?? bindKeys(devices), layout?.grid, buttonDevices, keypadCell),
  );
  const onScreen = $derived(onScreenKeys(layout, buttonDevices, bindings, { split, keypadCell }));

  /**
   * The saved buttons. The remote is mounted again for another activity or device, so one read
   * serves it; until it answers, and if it fails, More keys has the default ones.
   */
  async function loadLayout(): Promise<void> {
    layoutError = null;
    try {
      layout = (await getRemoteLayouts(http)).layouts?.[layoutKey];
    } catch (error) {
      layoutError = errorMessage(error);
    }
  }
  void loadLayout();

  let preview = $state<string | null>(null);
  let moreOpen = $state(false);
</script>

{#if modes.length > 1}
  <SegmentedTabs
    id={`${uid}-mode`}
    label={t('remote.modes')}
    segments={modes.map((id) => ({ id, label: t(MODE_LABELS[id]) }))}
    selected={mode}
    onselect={(id) => (chosenMode = id as Mode)}
    panelId={(id) => `${uid}-mode-${id}`}
  />
{/if}

<div
  class="body"
  class:wide={wide.current && mode === 'buttons'}
  role={modes.length > 1 ? 'tabpanel' : undefined}
  id={`${uid}-mode-${mode}`}
  aria-labelledby={modes.length > 1 ? segmentTabId(`${uid}-mode`, mode) : undefined}
>
  {#if mode === 'buttons'}
    <div class="keypad-column">
      <div class:with-actions={moreActions && !wide.current} class:split>
        <Keypad
          {split}
          {bindings}
          {sender}
          onmore={wide.current ? undefined : () => (moreOpen = true)}
          onpreview={(text) => (preview = text)}
        />
        {#if moreActions && !wide.current}
          <div class="actions">{@render moreActions()}</div>
        {/if}
      </div>
      <SendStatus {sender} {preview} />
    </div>
    {#if wide.current}
      <aside class="panel" aria-labelledby={`${uid}-more`}>
        <div class="panel-head">
          <h2 id={`${uid}-more`}>{t('remote.more_keys')}</h2>
          {#if moreActions}<div class="actions">{@render moreActions()}</div>{/if}
        </div>
        {@render more()}
      </aside>
    {/if}
  {:else if btDevice}
    <BtInput {mode} device={btDevice} {sender} />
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

{#snippet more()}
  {#if layoutError}
    <Banner
      tone="warning"
      message={t('remote.layout_failed', { error: layoutError })}
      action={{ label: t('actions.retry'), onclick: () => void loadLayout() }}
    />
  {/if}
  <MoreKeys
    {bindings}
    {onScreen}
    {devices}
    {numberDevice}
    {sender}
    onpreview={(text) => (preview = text)}
  />
{/snippet}

<style>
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

  /*
   * The keypad stays centred, and the actions are level with the More keys key: at the end of
   * the first row, or of the last one in the split layout.
   */
  .with-actions {
    display: grid;
    grid-template-columns: 1fr minmax(0, 440px) 1fr;
    align-items: start;
    column-gap: var(--space-2);
  }

  .with-actions.split {
    align-items: end;
  }

  .with-actions > :global(.keypad) {
    grid-column: 2;
  }

  .with-actions > .actions {
    margin-block: calc((var(--key-min) - var(--touch-min)) / 2);
  }

  .actions {
    display: flex;
    align-items: center;
    gap: var(--space-2);
  }

  .keypad-column > :global(.status) {
    text-align: center;
  }

  .panel {
    display: flex;
    flex: 1 1 0;
    flex-direction: column;
    gap: var(--space-4);
    min-width: 0;
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .panel-head {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
  }

  .panel h2 {
    margin: 0;
    font-size: var(--size-sheet-title);
    font-weight: 500;
  }
</style>
