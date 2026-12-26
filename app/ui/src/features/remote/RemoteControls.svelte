<script lang="ts">
  import type { Snippet } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import SegmentedTabs from '../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../lib/components/segmented-tabs';
  import Sheet from '../../lib/components/Sheet.svelte';
  import { initRemoteLayout } from '../../lib/design/remote-layout.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import {
    getRemoteLayouts,
    type LayoutButton,
    type RemoteLayouts,
  } from '../../lib/services/remote-layouts';
  import type { Device } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import SendStatus from '../devices/SendStatus.svelte';
  import { bluetoothDevice } from './bt-keys';
  import BtInput from './BtInput.svelte';
  import Keypad from './Keypad.svelte';
  import { bindKeys, type KeyBindings } from './keys';
  import MoreKeys from './MoreKeys.svelte';
  import { webLayout, webRemote } from './web-layout';

  /**
   * The remote engine (docs/UI_DESIGN.md 7.3): the modes its devices allow, the keypad with its
   * block and its grid, the status line, and More keys in a sheet. A running activity's
   * remote shows it for the activity's devices, a device page (7.5) for the device alone.
   */
  interface Props {
    /** The devices the keys send to. */
    devices: readonly Device[];
    /** The devices a saved on-screen button may send to. */
    buttonDevices: readonly Device[];
    /** The saved layout's key (`layoutKey`). */
    layoutKey: string;
    http: Pick<HubHttpClient, 'get'>;
    sender: CommandSender;
    /** The grid beside the block (section 6.1). */
    wide: { readonly current: boolean };
    /**
     * A key of the keypad that a default layout left in its slot: not an on-screen button. Given
     * for a layout that is the whole remote, whose keys a saved grid can change (savedKeypadKeys()).
     */
    keypadCell?: (button: LayoutButton, slot: number) => boolean;
    /** The keys before the saved layout's: the devices' guess when left out. */
    bindings?: KeyBindings;
    /** False while `bindings` can still change: a key they gain would move the others. */
    bound?: boolean;
    /** The number pad's device until another is picked, by id. */
    numberDevice?: string | null;
    /** Buttons next to More keys. */
    moreActions?: Snippet;
    /** Whether More keys has its button after the last key: else its opener sets `moreOpen`. */
    moreButton?: boolean;
    moreOpen?: boolean;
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
    bound = true,
    numberDevice,
    moreActions,
    moreButton = true,
    moreOpen = $bindable(false),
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

  let layouts = $state.raw<RemoteLayouts['layouts']>();
  let layoutError = $state<string | null>(null);
  /** Whether the read was answered: no key shows before, as the layout could move it. */
  let read = $state(false);
  const controlLayout = initRemoteLayout();
  const split = $derived(controlLayout.preference === 'split');
  const source = $derived({
    bindings: given ?? bindKeys(devices),
    devices: buttonDevices,
    keypadCell,
  });
  const remote = $derived(webRemote(webLayout(layouts, layoutKey, source), source));

  /**
   * The saved layouts. The remote is mounted again for another activity or device, so one read
   * serves it; if it fails, the remote has its default layout.
   */
  async function loadLayout(): Promise<void> {
    layoutError = null;
    try {
      layouts = (await getRemoteLayouts(http)).layouts;
    } catch (error) {
      layoutError = errorMessage(error);
    } finally {
      read = true;
    }
  }
  void loadLayout();

  let preview = $state<string | null>(null);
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
  role={modes.length > 1 ? 'tabpanel' : undefined}
  id={`${uid}-mode-${mode}`}
  aria-labelledby={modes.length > 1 ? segmentTabId(`${uid}-mode`, mode) : undefined}
>
  {#if mode === 'buttons'}
    {#if layoutError}
      <Banner
        tone="warning"
        message={t('remote.layout_failed', { error: layoutError })}
        action={{ label: t('actions.retry'), onclick: () => void loadLayout() }}
      />
    {/if}
    {#if read && bound}
      <Keypad {remote} {split} wide={wide.current} {sender} onpreview={(text) => (preview = text)}>
        {#snippet status()}<SendStatus {sender} {preview} />{/snippet}
        {#snippet actions()}
          {#if moreButton}
            <div class="actions">
              <Button
                variant="tonal"
                size="small"
                aria-haspopup="dialog"
                onclick={() => (moreOpen = true)}
              >
                {t('remote.more_keys')}
              </Button>
              {@render moreActions?.()}
            </div>
          {/if}
        {/snippet}
      </Keypad>
    {/if}
  {:else if btDevice}
    <BtInput {mode} device={btDevice} {sender} />
  {/if}
</div>

<Sheet
  open={moreOpen}
  title={t('remote.more_keys')}
  closeLabel={t('actions.close')}
  onclose={() => (moreOpen = false)}
>
  <MoreKeys {devices} {numberDevice} {sender} onpreview={(text) => (preview = text)} />
</Sheet>

<style>
  .body {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }

  .body :global(.status) {
    text-align: center;
  }
</style>
