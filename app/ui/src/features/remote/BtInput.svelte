<script lang="ts">
  import type { Snippet } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import { t, type MessageKey } from '../../lib/i18n/index.svelte';
  import { btHostState, type BtHub } from '../../lib/services/bluetooth';
  import { getHub } from '../../lib/services/hub.svelte';
  import { appStorage, type KeyValueStorage } from '../../lib/services/storage';
  import type { Device } from '../../lib/services/types';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import SendStatus from '../devices/SendStatus.svelte';
  import { deviceHost } from './bt-keys';
  import { BtSender } from './bt-sender.svelte';
  import Keyboard from './Keyboard.svelte';
  import Touchpad from './Touchpad.svelte';

  /**
   * The keyboard and touchpad modes of the remote (docs/UI_DESIGN.md 7.3, UI_INVENTORY 3.17 to
   * 3.21): what they send goes to `device`'s Bluetooth host, named on top with Release all; a key
   * the Hub cannot send there falls back to the device's own command through `sender`.
   */
  interface Props {
    mode: 'keyboard' | 'touchpad';
    device: Device;
    sender: CommandSender;
    ws?: BtHub;
    /** Keeps the touchpad's speed. */
    storage?: KeyValueStorage;
    /** Takes the place of "Target: <device>", such as a host picker. */
    target?: Snippet;
  }

  let { mode, device, sender, ws = getHub(), storage = appStorage(), target }: Props = $props();

  // The remote mounts this again for another activity, so one sender serves it.
  // svelte-ignore state_referenced_locally
  const bt = new BtSender(ws, sender);

  const HOST_STATES = {
    unknown: null,
    stopped: 'bt_input.host_stopped',
    connected: 'bt_input.host_connected',
    disconnected: 'bt_input.host_disconnected',
  } as const satisfies Record<string, MessageKey | null>;

  const hostState = $derived(HOST_STATES[btHostState(ws.btStatus, deviceHost(device))]);

  // One status line for the keys and for `sender`, such as the device page's Power: the one written
  // last says what went out, a repeat of the same text included. A key that falls back writes its
  // command's line on both, so it is said once.
  const status = {
    get status() {
      return bt.statusOrder > sender.statusOrder ? bt.status : sender.status;
    },
  };
</script>

<div class="bt-input">
  <div class="target">
    {#if target}
      {@render target()}
    {:else}
      <p>{t('bt_input.target', { device: device.name })}</p>
    {/if}
    {#if hostState}
      <p class="state" class:off={hostState !== 'bt_input.host_connected'}>{t(hostState)}</p>
    {/if}
    <Button variant="outlined" size="small" onclick={() => void bt.releaseAll(device)}>
      {t('bt_input.release_all')}
    </Button>
  </div>

  {#if mode === 'keyboard'}
    <Keyboard {device} sender={bt} {ws} />
  {:else}
    <Touchpad {device} sender={bt} {ws} {storage} />
  {/if}

  <SendStatus sender={status} />
</div>

<style>
  .bt-input {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    max-width: var(--page);
  }

  .target {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    justify-content: space-between;
    gap: var(--space-2);
  }

  .target p {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .target .state {
    margin-inline-end: auto;
  }

  .target .off {
    color: var(--error);
  }
</style>
