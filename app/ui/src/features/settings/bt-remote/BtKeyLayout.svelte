<script lang="ts">
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { keyLabel, keyName, type BtKey } from './b25-keys';
  import type { KeyState } from './b25-map';
  import { groups } from './bt-layouts';

  interface Props {
    /** Keys of the remote that the Hub has no name for, shown under Other keys. */
    extra?: readonly BtKey[];
    /** What the key does in the context, for its name: null when it is not mapped. */
    describe: (key: BtKey) => { state: KeyState; action: string | null };
    /** The context is a key layer. */
    inLayer?: boolean;
    onpick: (key: BtKey) => void;
    /** The key down on the remote now. */
    pressed?: string | null;
  }

  let { extra = [], describe, inLayer = false, onpick, pressed = null }: Props = $props();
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

<div role="group" aria-label={t('remote_map.picture_label')}>
  {#each groups as group (group.label)}
    <div class="section">
      <SectionLabel label={t(group.label)} level={3} />
      <div class="keys" role="group" aria-label={t(group.label)}>
        {#each group.label === 'b25.other_keys' ? [...group.keys, ...extra] : group.keys as key (key.id)}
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
            {#if action}<small>{action}</small>{/if}
          </button>
        {/each}
      </div>
    </div>
  {/each}
</div>

<style>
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

  .keys {
    gap: var(--space-2);
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(min(100%, 90px), 1fr));
  }
  small {
    display: block;
    font-weight: 400;
    font-size: var(--size-caption);
  }
  .section {
    width: min(100%, 320px);
    margin: var(--space-6) auto 0;
  }

  .key {
    min-height: 56px;
    min-width: 56px;
    overflow-wrap: anywhere;
    padding: var(--space-1);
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
