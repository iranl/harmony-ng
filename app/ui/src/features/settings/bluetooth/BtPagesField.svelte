<script lang="ts">
  import Chip from '../../../lib/components/Chip.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { BT_PAGES, type BtPage } from '../../../lib/services/types';
  import { togglePage } from './bt-model';

  /**
   * The HID pages a keyboard host gets (docs/API.md 6.2): at least one stays on, and a page the
   * host did not pair with cannot be turned on.
   */
  interface Props {
    pages: readonly BtPage[];
    /** The pages that can be on; every page by default. */
    allowed?: readonly BtPage[];
    disabled?: boolean;
    hint?: string;
    onchange: (pages: BtPage[]) => void;
  }

  let { pages, allowed = BT_PAGES, disabled = false, hint, onchange }: Props = $props();
</script>

<div class="pages" role="group" aria-label={t('bt.pages')}>
  <span class="label" aria-hidden="true">{t('bt.pages')}</span>
  {#each BT_PAGES as page (page)}
    {@const selected = pages.includes(page)}
    <Chip
      variant="filter"
      label={t(`bt.page_${page}`)}
      {selected}
      disabled={disabled || !allowed.includes(page) || (selected && pages.length === 1)}
      onchange={(on) => onchange(togglePage(pages, page, on))}
    />
  {/each}
  {#if hint}
    <p class="hint">{hint}</p>
  {/if}
</div>

<style>
  .pages {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }

  .label {
    flex-basis: 100%;
    font-size: var(--size-label);
    font-weight: 500;
  }

  .hint {
    flex-basis: 100%;
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    line-height: 1.4;
  }
</style>
