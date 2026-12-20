<script lang="ts">
  import star from '@phosphor-icons/core/assets/regular/star.svg?raw';
  import search from '@phosphor-icons/core/assets/regular/magnifying-glass.svg?raw';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { keyLabel, keyName, B25_KEYS, type BtKey } from './b25-keys';
  import type { KeyState } from './b25-map';

  import { appStorage } from '../../../lib/services/storage';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import B25Picture from './B25Picture.svelte';
  import { groups, pictures, pictureLayout } from './bt-layouts';

  interface Props {
    inLayer: boolean;
    /** What the key does in the context, for its name: null when it is not mapped. */
    describe: (key: BtKey) => { state: KeyState; action: string | null };
    onpick: (key: BtKey) => void;
    /** The key down on the remote now. */
    pressed?: string | null;
  }

  let { inLayer, describe, onpick, pressed = null }: Props = $props();

  const symbols = new Map([
    ['faves', phosphorPaths(star)],
    ['search', phosphorPaths(search)],
  ]);
  const preference = 'bt-remote-layout';
  let model = $state(appStorage().get(preference) ?? 'b25');
  // Only the local preview panel supplies a look. Keep the editor mounted while comparing.
  let look = $state('A');
  $effect(() => {
    if (import.meta.env.VITE_BT_PREVIEW) {
      const root = document.documentElement;
      const update = () => {
        look = root.dataset.mtLook ?? 'A';
      };
      update();
      const observer = new MutationObserver(update);
      observer.observe(root, { attributeFilter: ['data-mt-look'] });
      return () => observer.disconnect();
    }
  });
  const layout = $derived(pictureLayout(look === 'legacy' ? 'b25' : model));
</script>

{#snippet button(key: BtKey, physical = false)}
  {@const { state, action } = describe(key)}
  {@const face = physical ? B25_KEYS.find((k) => k.id === key.id) : undefined}
  {@const icon = physical ? (face?.icon ?? symbols.get(key.id)) : undefined}
  {@const label = keyLabel(key, state, action)}
  <button
    type="button"
    class="key {state}"
    class:pressed={pressed === key.id}
    data-key={key.id}
    aria-label={label}
    title={label}
    onclick={() => onpick(key)}
  >
    {#if icon}
      <Icon paths={icon} size={20} />
    {:else if face?.colour}
      <span class="stripe" style:background="var(--key-{face.colour})"></span>
      {keyName(key)}
    {:else}
      {keyName(key)}
    {/if}
    {#if !physical && look !== 'legacy' && action}<small>{action}</small>{/if}
  </button>
{/snippet}

{#if look === 'A'}
  <div class="picker">
    <SelectField
      label={t('b25.model')}
      options={[...pictures, { value: 'plain', label: t('b25.plain') }]}
      value={model}
      onchange={(value) => {
        model = value;
        appStorage().set(preference, value);
      }}
    />
  </div>
{/if}
<B25Picture
  showPicture={look !== 'B' && layout.picture?.value === 'b25'}
  {describe}
  {inLayer}
  {pressed}
  {onpick}
/>
{#if look === 'B'}
  {#each groups as group (group.label)}
    <div class="section">
      <SectionLabel label={t(group.label)} level={3} />
      <div class="keys grid" role="group" aria-label={t(group.label)}>
        {#each group.keys as key (key.id)}{@render button(key)}{/each}
      </div>
    </div>
  {/each}
{:else}
  {#if layout.picture?.rows.length}
    <div class="shell {model}" role="group" aria-label={layout.picture.label}>
      {#each layout.picture.rows as row, i (i)}
        <div class="row">
          {#each row as key, j (j)}
            {#if key}{@render button(key, true)}{:else}<span></span>{/if}
          {/each}
        </div>
      {/each}
    </div>
  {/if}
  <div class="section">
    {#if layout.picture}<SectionLabel label={t('b25.other_keys')} level={3} />{/if}
    {#if look === 'legacy'}<p class="hint">{t('b25.other_keys_hint')}</p>{/if}
    <div
      class="keys"
      class:grid={look !== 'legacy'}
      role="group"
      aria-label={layout.picture ? t('b25.other_keys') : t('b25.plain')}
    >
      {#each layout.remaining as key (key.id)}{@render button(key)}{/each}
    </div>
  </div>
{/if}

<style>
  .picker {
    margin-bottom: var(--space-4);
  }
  .shell {
    width: min(100%, 304px);
    margin: auto;
    padding: var(--space-5) var(--space-3);
    border: 1px solid var(--outline);
    border-radius: 40px;
    background: var(--key);
    display: grid;
    gap: var(--space-2);
  }
  .buzz {
    border-radius: 24px 24px 42px 42px;
  }
  .onn {
    border-radius: 60px;
    padding-block: var(--space-6);
  }
  .row {
    display: grid;
    grid-auto-flow: column;
    grid-auto-columns: 1fr;
    gap: var(--space-1);
  }
  .row .key,
  .keys.grid .key {
    padding: var(--space-1);
    overflow-wrap: anywhere;
    min-width: 56px;
    min-height: 56px;
  }
  .row .key {
    border-radius: var(--radius-full);
  }
  .row .key[data-key='select'] {
    font-size: var(--size-label);
  }
  .stripe {
    display: block;
    width: 60%;
    height: 8px;
    margin: auto;
    border-radius: var(--radius-full);
  }
  .keys.grid {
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
