<script lang="ts">
  import Icon from '../../../lib/components/Icon.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { B25_KEYS, keyLabel, keyName, type B25Key } from './b25-keys';
  import type { KeyState } from './b25-map';

  /**
   * The Homatics B25 with its 38 keys (docs/UI_INVENTORY.md 10.04). Each key shows whether it is
   * mapped in the context, only by the no-activity default (in a key layer, left to the activity),
   * or not at all, and opens its mapping. A key down on the remote now is lit.
   */
  interface Props {
    showPicture: boolean;
    /** What the key does in the context, for its name: null when it is not mapped. */
    describe: (key: B25Key) => { state: KeyState; action: string | null };
    /** The context is a key layer. */
    inLayer?: boolean;
    onpick: (key: B25Key) => void;
    /** The key down on the remote now. */
    pressed?: string | null;
  }

  let { showPicture, describe, inLayer = false, onpick, pressed = null }: Props = $props();

  function label(key: B25Key): string {
    const { state, action } = describe(key);
    return keyLabel(key, state, action);
  }
</script>

<ul class="legend">
  {#if inLayer}
    <li><span class="swatch mapped"></span>{t('b25.legend_in_layer')}</li>
    <li><span class="swatch activity"></span>{t('b25.legend_from_activity')}</li>
  {:else}
    <li><span class="swatch mapped"></span>{t('b25.legend_mapped')}</li>
    <li><span class="swatch inherited"></span>{t('b25.legend_inherited')}</li>
    <li><span class="swatch unmapped"></span>{t('b25.legend_unmapped')}</li>
  {/if}
</ul>

{#if showPicture}
  <div class="remote" role="group" aria-label={t('b25.picture')}>
    {#each B25_KEYS as key (key.id)}
      {@const [left, top, width, height] = key.box}
      <button
        type="button"
        class="key {key.shape} {describe(key).state}"
        class:pressed={pressed === key.id}
        data-key={key.id}
        style:left="{left}%"
        style:top="{top}%"
        style:width="{width}%"
        style:height="{height}%"
        style:--colour={key.colour ? `var(--key-${key.colour})` : undefined}
        aria-label={label(key)}
        title={label(key)}
        onclick={() => onpick(key)}
      >
        {#if key.icon}
          <Icon paths={key.icon} size={20} />
        {:else if key.shape === 'ok'}
          <span aria-hidden="true">{keyName(key)}</span>
        {:else if key.text}
          <span aria-hidden="true">{key.text}</span>
        {/if}
      </button>
    {/each}
  </div>
{/if}

<style>
  .remote {
    position: relative;
    width: min(100%, 320px);
    /* The legacy picture's 191 by 898, cut below its last key. */
    aspect-ratio: 191 / 754;
    margin-inline: auto;
    border: 1px solid var(--outline);
    border-radius: 48px 48px 32px 32px;
    background: var(--key);
  }

  .key {
    position: absolute;
    display: flex;
    align-items: center;
    justify-content: center;
    padding: 0;
    border: 2px solid transparent;
    border-radius: var(--radius-full);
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

  .legend {
    display: flex;
    flex-wrap: wrap;
    justify-content: center;
    gap: var(--space-2) var(--space-4);
    margin: 0 0 var(--space-4);
    padding: 0;
    list-style: none;
    font-size: var(--size-subtitle);
  }

  .legend li {
    display: flex;
    align-items: center;
    gap: var(--space-2);
  }

  .swatch {
    width: 16px;
    height: 16px;
    border: 2px solid transparent;
    border-radius: var(--radius-full);
    background: var(--key-raised);
  }

  .key:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  .rect,
  .app {
    border-radius: var(--radius-key);
  }

  .ok {
    font-size: var(--size-label);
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

  .colour {
    background: var(--colour);
  }

  /* Down on the remote now: lit, whatever the key's mapping (the class twice, to weigh more than
     the state's). */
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
