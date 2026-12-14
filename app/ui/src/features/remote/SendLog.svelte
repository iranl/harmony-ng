<script lang="ts">
  import { formatDate, t } from '../../lib/i18n/index.svelte';
  import type { CommandSender, SentCommand } from '../devices/command-sender.svelte';

  /** The presses of this remote, newest first: when, which key, and whether the Hub took it. */
  let { sender }: { sender: Pick<CommandSender, 'log'> } = $props();

  function outcome(sent: SentCommand): string {
    if (sent.pending) return t('remote.log_sending');
    return sent.error === undefined
      ? t('remote.log_sent')
      : t('remote.log_failed', { error: sent.error });
  }
</script>

{#if sender.log.length === 0}
  <p class="empty">{t('remote.log_empty')}</p>
{:else}
  <ol class="log">
    {#each sender.log as sent (sent.id)}
      <li class:failed={sent.error !== undefined}>
        <time>{formatDate(sent.at, { timeStyle: 'medium' })}</time>
        <span class="what">
          {sent.label
            ? t('remote.key_target', {
                key: sent.label,
                device: sent.device,
                command: sent.command,
              })
            : t('remote.log_command', { device: sent.device, command: sent.command })}
        </span>
        <span class="outcome">{outcome(sent)}</span>
      </li>
    {/each}
  </ol>
{/if}

<style>
  .empty {
    margin: 0;
    color: var(--text-variant);
  }

  .log {
    display: flex;
    flex-direction: column;
    margin: 0;
    padding: 0;
    list-style: none;
  }

  .log li {
    display: grid;
    grid-template-columns: auto 1fr;
    column-gap: var(--space-3);
    padding: var(--space-2) 0;
    border-bottom: 1px solid var(--divider);
    font-size: var(--size-subtitle);
  }

  time {
    color: var(--text-variant);
    font-variant-numeric: tabular-nums;
  }

  .what {
    overflow-wrap: anywhere;
  }

  .outcome {
    grid-column: 2;
    color: var(--text-variant);
  }

  .failed .outcome {
    color: var(--error);
  }
</style>
