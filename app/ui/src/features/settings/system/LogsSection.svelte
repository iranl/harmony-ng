<script lang="ts">
  import { onMount, tick, untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getLogs, setLogLevel } from '../../../lib/services/system';
  import { LOG_SOURCES, type LogLevel, type LogSource } from '../../../lib/services/types';

  /**
   * The Hub's logs (docs/UI_INVENTORY.md 16.07, 16.09): one source at a time, read again on
   * demand or every few seconds while the auto refresh is on, and how much the Hub writes.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    /** The level the Hub runs at, from its system info; null until read. */
    level: LogLevel | null;
    /** The Hub answers: the timer reads only then. */
    connected?: boolean;
    refreshMs?: number;
  }

  let { http, level, connected = true, refreshMs = 3000 }: Props = $props();

  let source = $state<LogSource>('daemon');
  let text = $state('');
  let error = $state('');
  let autoRefresh = $state(false);
  // The level the Hub last confirmed: its system info, then each change it accepted.
  let confirmedLevel = $derived<LogLevel | null>(level);
  // The confirmed level, or the one just chosen until the Hub answers.
  let chosenLevel = $derived<LogLevel | null>(confirmedLevel);
  let pre = $state<HTMLPreElement>();
  let reads = 0;
  /** The source of the text shown. */
  let shown: LogSource | null = null;
  /** The source of the read under way: one at a time, so a slow Hub does not pile them up. */
  let inFlight: LogSource | null = null;

  async function read(): Promise<void> {
    const wanted = source;
    if (inFlight === wanted) return;
    inFlight = wanted;
    const read = (reads += 1);
    try {
      const logs = await getLogs(http, wanted);
      // The source changed meanwhile: the read of the new one is on its way.
      if (read !== reads) return;
      // A reader at the end follows it; one who scrolled up stays where they are. Another log
      // opens at its end.
      const atEnd =
        wanted !== shown || !pre || pre.scrollHeight - pre.scrollTop - pre.clientHeight < 16;
      shown = wanted;
      text = logs.logs;
      error = '';
      await tick();
      if (pre && atEnd) pre.scrollTop = pre.scrollHeight;
    } catch (failure) {
      if (read === reads) error = failure instanceof Error ? failure.message : '';
    } finally {
      if (read === reads) inFlight = null;
    }
  }

  onMount(() => void read());

  // Cleared when the switch goes off and when the page is left.
  $effect(() => {
    if (!autoRefresh) return;
    const timer = setInterval(() => {
      if (connected && !document.hidden) void read();
    }, refreshMs);
    return () => clearInterval(timer);
  });

  const sourceOptions = $derived(
    LOG_SOURCES.map((value) => ({ value, label: t(`logs.source_${value}`) })),
  );

  const levelOptions = $derived(
    ([1, 2, 3, 0] as const).map((value) => ({
      value,
      label: t(`logs.level_${value}`),
      description: t(`logs.level_${value}_hint`),
    })),
  );

  async function changeLevel(value: string | number): Promise<void> {
    try {
      const answer = await setLogLevel(http, Number(value) as LogLevel);
      confirmedLevel = answer.log_level;
      appSnackbar().show(
        t(answer.rf_applied === false ? 'logs.level_saved_rf' : 'logs.level_saved'),
      );
    } catch (failure) {
      chosenLevel = untrack(() => confirmedLevel);
      appSnackbar().show(
        t('logs.level_failed', { error: failure instanceof Error ? failure.message : '' }),
      );
    }
  }
</script>

<SectionLabel label={t('logs.title')} />
<div class="controls">
  <SelectField
    label={t('logs.source')}
    options={sourceOptions}
    bind:value={source}
    onchange={() => void read()}
  />
  <SwitchRow label={t('logs.auto_refresh')} bind:checked={autoRefresh} />
  <div class="actions">
    <Button variant="tonal" onclick={() => void read()}>{t('logs.refresh')}</Button>
  </div>
</div>
{#if error}
  <p class="error">{t('logs.load_failed', { error })}</p>
{/if}
<!-- A scrolling region: keyboard users reach it to scroll the log. -->
<!-- svelte-ignore a11y_no_noninteractive_tabindex -->
<pre class="log" bind:this={pre} role="region" tabindex="0" aria-label={t('logs.text')}>{text ||
    t('logs.empty')}</pre>

<SectionLabel label={t('logs.level')} />
{#if chosenLevel !== null}
  <RadioGroup
    label={t('logs.level')}
    options={levelOptions}
    bind:value={chosenLevel}
    onchange={(value) => void changeLevel(value)}
  />
{/if}

<style>
  .controls {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
  }

  .log {
    max-height: 24rem;
    margin: var(--space-3) 0 0;
    padding: var(--space-3);
    overflow: auto;
    border-radius: var(--radius-key);
    background: var(--key);
    color: var(--text);
    font-family: var(--font-mono);
    font-size: var(--size-caption);
    line-height: 1.5;
    white-space: pre-wrap;
    overflow-wrap: anywhere;
  }

  .log:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  .error {
    margin: var(--space-2) 0 0;
    color: var(--error);
    font-size: var(--size-label);
  }
</style>
