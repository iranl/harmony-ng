<script lang="ts">
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { keyLabel, keyName, OTHER_KEYS, type BtKey } from './b25-keys';
  import type { KeyState } from './b25-map';

  /**
   * The keys `hub_btstack` names that the B25 has not (other remotes': the Homatics BIG's, the
   * BuzzTV BT-350's), under its picture. Each shows its mapping in the context (in a key layer,
   * whether the layer maps it) as the picture's keys do, lights while it is down on the remote,
   * and opens its mapping.
   */
  interface Props {
    /** What the key does in the context, for its name: null when it is not mapped. */
    describe: (key: BtKey) => { state: KeyState; action: string | null };
    onpick: (key: BtKey) => void;
    /** The key down on the remote now. */
    pressed?: string | null;
  }

  let { describe, onpick, pressed = null }: Props = $props();
</script>

<div class="other">
  <SectionLabel id="bt-other-keys" label={t('b25.other_keys')} level={3} />
  <p class="hint">{t('b25.other_keys_hint')}</p>
  <div class="keys" role="group" aria-labelledby="bt-other-keys">
    {#each OTHER_KEYS as key (key.id)}
      {@const { state, action } = describe(key)}
      <button
        type="button"
        class="key {state}"
        class:pressed={pressed === key.id}
        data-key={key.id}
        aria-label={keyLabel(key, state, action)}
        onclick={() => onpick(key)}
      >
        {keyName(key)}
      </button>
    {/each}
  </div>
</div>

<style>
  .other {
    width: min(100%, 320px);
    margin: var(--space-6) auto 0;
  }

  .hint {
    margin: 0 0 var(--space-3);
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .keys {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  /* As the picture's keys: the same three states, the same lit key. */
  .key {
    min-height: 48px;
    padding: 0 var(--space-4);
    border: 2px solid transparent;
    border-radius: var(--radius-key);
    background: var(--key-raised);
    color: var(--text);
    font: inherit;
    font-size: var(--size-caption);
    font-weight: 600;
    cursor: pointer;
    transition:
      background var(--dur-short) var(--ease-standard),
      opacity var(--dur-short) var(--ease-standard);
  }

  .key:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  /* docs/UI_DESIGN.md 3.2: a key with no command stays in place at 35% opacity. */
  .unmapped {
    opacity: 0.35;
  }

  .mapped {
    border-color: var(--primary);
    background: var(--primary-container);
    color: var(--on-primary-container);
  }

  .inherited,
  .activity {
    border-style: dashed;
    border-color: var(--outline);
  }

  .key.pressed.pressed {
    opacity: 1;
    border-color: var(--primary);
    background: var(--primary);
    color: var(--on-primary);
    transition: none;
  }

  @media (forced-colors: active) {
    .key.pressed.pressed {
      border-color: Highlight;
      background: Highlight;
      color: HighlightText;
    }
  }
</style>
