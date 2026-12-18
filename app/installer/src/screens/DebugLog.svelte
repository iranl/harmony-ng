<script lang="ts">
  import Button from '@ui/lib/components/Button.svelte';
  import Chip from '@ui/lib/components/Chip.svelte';
  import { copyText } from '@ui/lib/components/clipboard';
  import Disclosure from '@ui/lib/components/Disclosure.svelte';
  import { formatDate } from '@ui/lib/i18n/index.svelte';
  import type { LogLevel } from '../lib/backend';
  import { ti } from '../lib/i18n/index.svelte';
  import { actionError, type Install, type LogEntry } from '../lib/install.svelte';
  import { actionErrorText } from '../lib/messages';

  interface Props {
    install: Install;
  }

  let { install }: Props = $props();

  const LEVELS: readonly LogLevel[] = ['debug', 'info', 'warn', 'error'];
  /** How close to the bottom still counts as following the new lines, in pixels. */
  const FOLLOW_SLACK = 8;

  // Debug lines are the most numerous: hidden until asked for, one click away.
  let shown = $state<Record<LogLevel, boolean>>({
    debug: false,
    info: true,
    warn: true,
    error: true,
  });
  let status = $state('');
  let viewport = $state<HTMLElement>();
  /** True while the user has not scrolled up: new lines scroll into view. */
  let following = true;

  const visible = $derived(install.log.filter((entry) => shown[entry.level]));

  function time(entry: LogEntry): string {
    return formatDate(entry.time, {
      hour: '2-digit',
      minute: '2-digit',
      second: '2-digit',
      hour12: false,
    });
  }

  /** A line as text, for Copy. */
  function text(entry: LogEntry): string {
    const source = entry.source ? ` ${entry.source}` : '';
    return `${time(entry)} ${entry.level}${source} ${entry.message}`;
  }

  function onscroll(): void {
    if (!viewport) return;
    following = viewport.scrollTop + viewport.clientHeight >= viewport.scrollHeight - FOLLOW_SLACK;
  }

  $effect(() => {
    void visible.length;
    if (following && viewport) viewport.scrollTop = viewport.scrollHeight;
  });

  async function copy(): Promise<void> {
    const copied = await copyText(visible.map(text).join('\n'));
    status = copied ? ti('log.copied') : ti('log.copy_failed');
  }

  async function exportLog(): Promise<void> {
    try {
      const path = await install.exportLog(ti('log.file'));
      if (path !== null) status = ti('log.saved', { path });
    } catch (error) {
      status = ti('log.save_failed', { error: actionErrorText(actionError(error)) });
    }
  }
</script>

<section class="debug-log">
  <Disclosure title={ti('log.title')} open>
    <div class="toolbar">
      <div class="filters" role="group" aria-label={ti('log.filter')}>
        {#each LEVELS as level (level)}
          <Chip
            variant="filter"
            label={ti(`log.filter_${level}` as const)}
            bind:selected={shown[level]}
          />
        {/each}
      </div>
      <div class="actions">
        <Button
          variant="text"
          size="small"
          disabled={visible.length === 0}
          onclick={() => void copy()}
        >
          {ti('log.copy')}
        </Button>
        <Button variant="text" size="small" onclick={() => void exportLog()}>
          {ti('log.export')}
        </Button>
      </div>
    </div>

    <!-- A log, but not announced: debug lines come by the hundred. The steps are announced.
    Focusable so the keyboard can scroll it (a scrolling region must be). -->
    <!-- svelte-ignore a11y_no_noninteractive_tabindex -->
    <div
      class="lines"
      role="log"
      aria-live="off"
      aria-label={ti('log.title')}
      tabindex="0"
      bind:this={viewport}
      {onscroll}
    >
      {#each visible as entry (entry.id)}
        <p
          class="line {entry.level}"
          class:reply={entry.source === 'hub' || entry.source === 'remote'}
          class:sent={entry.source !== undefined &&
            entry.source !== 'hub' &&
            entry.source !== 'remote'}
        >
          <span class="time">{time(entry)}</span>
          <span class="tag">{ti(`log.level_${entry.level}` as const)}</span>
          {#if entry.source}<span class="tag source">{entry.source}</span>{/if}
          <span class="message">{entry.message}</span>
        </p>
      {:else}
        <p class="empty">{ti('log.empty')}</p>
      {/each}
    </div>
    <!-- Entries, as filtered and exported: a reply over several lines is one entry. -->
    <p class="meta">{ti('log.shown', { shown: visible.length, total: install.log.length })}</p>
    <p class="meta" role="status">{status}</p>
  </Disclosure>
</section>

<style>
  .toolbar {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
    margin-bottom: var(--space-2);
  }

  .filters,
  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .lines {
    /* The window may give it more room: beside the steps, it takes the window's height. */
    max-height: var(--debug-log-height, 18rem);
    overflow-y: auto;
    padding: var(--space-2);
    border: 1px solid var(--divider);
    border-radius: var(--radius-chip);
    background: var(--card);
    font-family: var(--font-mono);
    font-size: var(--size-caption);
    line-height: 1.5;
  }

  .lines:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  .line {
    margin: 0;
    padding: 1px var(--space-1);
    overflow-wrap: anywhere;
    white-space: pre-wrap;
  }

  .time,
  .tag {
    color: var(--text-variant);
    margin-right: var(--space-1);
  }

  .tag {
    text-transform: uppercase;
  }

  /* What the installer sends: commands, requests, its tools' output. */
  .sent .message {
    color: var(--primary);
  }

  /* What the Hub answers. */
  .reply {
    border-left: 2px solid var(--divider);
    margin-left: var(--space-3);
  }

  .reply .message {
    color: var(--text-variant);
  }

  .warn .message {
    color: var(--warning);
  }

  .error .message {
    color: var(--error);
  }

  .empty,
  .meta {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .meta {
    margin-top: var(--space-1);
  }
</style>
