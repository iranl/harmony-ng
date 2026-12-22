<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { formatDate, t } from '../../../lib/i18n/index.svelte';
  import type { BtLogEntry } from './bt-log.svelte';

  /** The diagnostics log of the Bluetooth page (docs/UI_INVENTORY.md 8.06), newest first. */
  interface Props {
    entries: readonly BtLogEntry[];
    onclear: () => void;
  }

  let { entries, onclear }: Props = $props();
</script>

<div class="head">
  <SectionLabel label={t('bt.diagnostics')} id="bt-diagnostics" />
  <Button variant="text" size="small" disabled={!entries.length} onclick={onclear}>
    {t('bt.clear_log')}
  </Button>
</div>
<div class="log" role="log" aria-labelledby="bt-diagnostics">
  {#each entries as entry (entry.id)}
    <p>
      <time datetime={new Date(entry.at).toISOString()}>
        {formatDate(entry.at, { timeStyle: 'medium' })}
      </time>
      {t(entry.key, entry.params)}
    </p>
  {:else}
    <p class="empty">{t('bt.log_empty')}</p>
  {/each}
</div>

<style>
  /* A section after others, as SectionLabel spaces itself when it is not a first child. */
  .head {
    margin-top: var(--space-6);
    display: flex;
    align-items: flex-end;
    justify-content: space-between;
    gap: var(--space-3);
  }

  .log {
    max-height: 16rem;
    overflow-y: auto;
    padding: var(--space-3) var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
    font-size: var(--size-subtitle);
    line-height: 1.5;
  }

  .log p {
    margin: 0;
  }

  time {
    margin-inline-end: var(--space-2);
    color: var(--text-variant);
    font-family: var(--font-mono);
  }

  .empty {
    color: var(--text-variant);
  }
</style>
