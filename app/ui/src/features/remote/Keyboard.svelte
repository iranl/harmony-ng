<script lang="ts">
  import downIcon from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
  import leftIcon from '@phosphor-icons/core/assets/regular/caret-left.svg?raw';
  import rightIcon from '@phosphor-icons/core/assets/regular/caret-right.svg?raw';
  import upIcon from '@phosphor-icons/core/assets/regular/caret-up.svg?raw';
  import { SvelteSet } from 'svelte/reactivity';
  import Icon from '../../lib/components/Icon.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { btHostKeys, type BtHub } from '../../lib/services/bluetooth';
  import type { Device, DeviceCommand } from '../../lib/services/types';
  import type { SendOptions } from '../devices/command-sender.svelte';
  import {
    btRemoteKey,
    deviceHost,
    KEYBOARD_ROWS,
    MEDIA_KEYS,
    MODIFIER_LABELS,
    NAV_KEYS,
    type BtKey,
    type BtModifier,
  } from './bt-keys';
  import type { BtSender } from './bt-sender.svelte';
  import BtTextField from './BtTextField.svelte';
  import RemoteKeyButton from './RemoteKey.svelte';

  /**
   * The keyboard mode (docs/UI_DESIGN.md 7.3, UI_INVENTORY 3.17, 3.18, 9.02 to 9.04, 9.06): the
   * text box, the D-pad with Back, Home and Menu, the media keys, and the full keyboard with its
   * modifiers. Every key is a remote key: a held one stays down on the host, which repeats it.
   */
  interface Props {
    device: Device;
    sender: Pick<BtSender, 'send'>;
    ws: BtHub;
  }

  let { device, sender, ws }: Props = $props();

  const uid = $props.id();
  const icons = {
    up: phosphorPaths(upIcon),
    down: phosphorPaths(downIcon),
    left: phosphorPaths(leftIcon),
    right: phosphorPaths(rightIcon),
  };

  // A media or PS3 host takes only some keys: the line says which.
  const hostKeys = $derived(btHostKeys(ws.btStatus, deviceHost(device)));

  const modifiers = new SvelteSet<BtModifier>();

  function toggle(modifier: BtModifier): void {
    if (!modifiers.delete(modifier)) modifiers.add(modifier);
  }

  /**
   * The modifiers apply to the next key, then let go once it is sent: after its tap, or its
   * release when it was held (letting go at its press would rebuild the key and end the hold).
   */
  const keySender = {
    send: async (target: Device, command: DeviceCommand, options: SendOptions = {}) => {
      const { action = 'tap' } = options;
      if (action === 'tap' || action === 'release') modifiers.clear();
      await sender.send(target, command, options);
    },
  };

  // A consumer key takes no modifier: the toggles stay on for the next keyboard key.
  const key = (bt: BtKey) => btRemoteKey(bt, device, bt.consumer ? undefined : modifiers);
  const senderOf = (bt: BtKey) => (bt.consumer ? sender : keySender);
</script>

<div class="keyboard">
  {#if hostKeys !== 'keyboard'}
    <p class="no-keyboard" role="status">
      {t(hostKeys === 'ps3' ? 'bt_input.ps3_host' : 'bt_input.no_keyboard_page', {
        device: device.name,
      })}
    </p>
  {/if}
  <BtTextField {device} {ws} />

  <div class="blocks">
    <section aria-labelledby={`${uid}-nav`}>
      <SectionLabel id={`${uid}-nav`} label={t('bt_input.navigation')} />
      <div class="dpad">
        <div class="up">{@render iconKey(NAV_KEYS.up, icons.up)}</div>
        <div class="left">{@render iconKey(NAV_KEYS.left, icons.left)}</div>
        <div class="ok">
          <RemoteKeyButton
            key={key(NAV_KEYS.select)}
            sender={senderOf(NAV_KEYS.select)}
            shape="round"
          />
        </div>
        <div class="right">{@render iconKey(NAV_KEYS.right, icons.right)}</div>
        <div class="down">{@render iconKey(NAV_KEYS.down, icons.down)}</div>
      </div>
      <div class="row">
        {#each [NAV_KEYS.back, NAV_KEYS.home, NAV_KEYS.menu] as bt (bt.code)}
          <RemoteKeyButton key={key(bt)} sender={senderOf(bt)} />
        {/each}
      </div>
    </section>

    <section aria-labelledby={`${uid}-media`}>
      <SectionLabel id={`${uid}-media`} label={t('bt_input.media')} />
      <div class="media">
        {#each MEDIA_KEYS as bt (bt.code)}
          <RemoteKeyButton key={key(bt)} sender={senderOf(bt)} />
        {/each}
      </div>
    </section>
  </div>

  <section aria-labelledby={`${uid}-keys`}>
    <SectionLabel id={`${uid}-keys`} label={t('bt_input.keyboard')} />
    <!-- Wider than a phone: the rows scroll sideways, together. -->
    <div class="rows" role="group" aria-labelledby={`${uid}-keys`}>
      <div class="grid">
        {#each KEYBOARD_ROWS as row, index (index)}
          <div class="key-row">
            {#each row.before ?? [] as modifier (modifier)}
              {@render modifierKey(modifier)}
            {/each}
            {#each row.keys as bt (bt.code)}
              <RemoteKeyButton key={key(bt)} sender={senderOf(bt)} />
            {/each}
          </div>
        {/each}
      </div>
    </div>
  </section>
</div>

{#snippet iconKey(bt: BtKey, paths: readonly string[])}
  <RemoteKeyButton key={key(bt)} sender={senderOf(bt)} shape="round">
    <Icon {paths} />
  </RemoteKeyButton>
{/snippet}

{#snippet modifierKey(modifier: BtModifier)}
  <button
    type="button"
    class="modifier"
    aria-pressed={modifiers.has(modifier)}
    onclick={() => toggle(modifier)}
  >
    {t(MODIFIER_LABELS[modifier])}
  </button>
{/snippet}

<style>
  .no-keyboard {
    margin: 0;
    color: var(--error);
    font-size: var(--size-subtitle);
  }

  .keyboard {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
  }

  .blocks {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(260px, 1fr));
    gap: var(--space-5);
  }

  .dpad {
    display: grid;
    grid-template-areas: '. up .' 'left ok right' '. down .';
    grid-template-columns: repeat(3, var(--key-min));
    justify-content: center;
    gap: var(--space-2);
  }

  .up {
    grid-area: up;
  }

  .left {
    grid-area: left;
  }

  .ok {
    grid-area: ok;
  }

  .right {
    grid-area: right;
  }

  .down {
    grid-area: down;
  }

  .dpad > div {
    display: flex;
  }

  .dpad :global(.remote-key) {
    flex: 1;
  }

  .row {
    display: flex;
    justify-content: center;
    gap: var(--space-2);
    margin-top: var(--space-3);
  }

  .media {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(88px, 1fr));
    gap: var(--space-2);
  }

  .rows {
    --key-min: 40px;
    overflow-x: auto;
    padding-bottom: var(--space-2);
  }

  /* As wide as the longest row, so every row lines up with it while they scroll. */
  .grid {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    width: max-content;
    min-width: 100%;
  }

  .key-row {
    display: flex;
    gap: var(--space-1);
  }

  .key-row > :global(.remote-key) {
    flex: 1 0 var(--key-min);
  }

  .modifier {
    flex: 1 0 64px;
    min-height: var(--key-min);
    padding: var(--space-1) var(--space-2);
    border: 0;
    border-radius: var(--radius-key);
    background: var(--key);
    color: var(--text);
    font: inherit;
    font-size: var(--size-caption);
    font-weight: 500;
    cursor: pointer;
  }

  .modifier[aria-pressed='true'] {
    background: var(--primary);
    color: var(--on-primary);
  }

  .modifier:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }
</style>
