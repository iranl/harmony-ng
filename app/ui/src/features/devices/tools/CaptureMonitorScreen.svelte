<script lang="ts">
  import { onDestroy, untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import CodeBlock from '../../../lib/components/CodeBlock.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import StatusDot from '../../../lib/components/StatusDot.svelte';
  import { formatNumber, t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { setIrCapture } from '../../../lib/services/ir';
  import { errorMessage } from '../../../lib/util/errors';
  import { capturedSignal, MAX_SIGNALS, type CapturedSignal } from './capture';

  /**
   * The capture monitor (docs/UI_DESIGN.md 7.5, Tools): turns the Hub's IR capture mode on
   * (docs/API.md 5.5) and lists each press its receiver sees. The mode keeps the receiver busy
   * for every client, so the screen turns off what it turned on when it is left or the page closes.
   * The Hub has one mode for all clients: Stop also ends one that another client started.
   */
  interface Props {
    http?: Pick<HubHttpClient, 'post'>;
    hub?: Pick<HubStore, 'snapshot' | 'irCapture' | 'irReceived' | 'connection'>;
  }

  let { http = appHubHttp, hub = getHub() }: Props = $props();

  const supported = $derived(hub.snapshot?.hub.capabilities.includes('ir_capture') ?? true);
  /**
   * The Hub's answer to this screen's last change, until a newer `ir_capture` event: while the
   * socket is down no event comes, and the button would still offer Start after a start that worked.
   */
  let answer = $state.raw<{ on: boolean; after: HubStore['irCapture'] } | null>(null);
  const on = $derived(
    answer?.after === hub.irCapture ? answer.on : (hub.irCapture?.ir_capture ?? false),
  );
  const receiverError = $derived(on ? hub.irCapture?.ir_capture_error : undefined);

  let busy = $state(false);
  let failure = $state('');
  let signals = $state.raw<readonly CapturedSignal[]>([]);
  let received = 0;
  /** Whether this screen turned the mode on: only then does it turn it off. */
  let startedHere = $state(false);
  let left = false;

  // The press already in the store came before this screen: only the next ones are listed.
  // svelte-ignore state_referenced_locally
  const before = hub.irReceived;
  $effect(() => {
    const event = hub.irReceived;
    if (!event || event === before) return;
    untrack(() => {
      received += 1;
      signals = [capturedSignal(received, event), ...signals].slice(0, MAX_SIGNALS);
    });
  });

  // Turned off elsewhere (another client, Home Assistant): no longer this screen's to turn off.
  $effect(() => {
    if (!on) startedHere = false;
  });

  async function setMode(enabled: boolean): Promise<void> {
    busy = true;
    failure = '';
    try {
      const reply = await setIrCapture(http, enabled);
      answer = { on: reply.ir_capture, after: hub.irCapture };
      startedHere = reply.ir_capture;
      // Left while the Hub was turning it on: turn it off again.
      if (left && enabled) turnOff();
    } catch (error) {
      failure = t('ir_tools.capture_failed', { error: errorMessage(error) });
    } finally {
      busy = false;
    }
  }

  function turnOff(keepalive = false): void {
    if (!startedHere) return;
    startedHere = false;
    setIrCapture(http, false, { keepalive }).catch(() => undefined);
  }

  // The page closing does not destroy the screen: say it to the Hub before it goes.
  function onpagehide(): void {
    turnOff(true);
  }

  onDestroy(() => {
    left = true;
    turnOff();
  });

  const formatDuration = (ms: number) => formatNumber(ms, { maximumFractionDigits: 1 });
  const signalDetails = (signal: CapturedSignal) =>
    [
      signal.carrierKhz === null
        ? t('ir_tools.carrier_unknown')
        : t('ir_tools.carrier', {
            khz: formatNumber(signal.carrierKhz, { maximumFractionDigits: 1 }),
          }),
      t('ir_tools.timings', { count: signal.timings.length }),
      t('ir_tools.duration', { ms: formatDuration(signal.durationMs) }),
    ].join(' · ');
</script>

<svelte:window {onpagehide} />

{#if !supported}
  <EmptyState message={t('ir_tools.capture_unsupported')} />
{:else}
  <div class="screen">
    <p class="intro">{t('ir_tools.capture_intro')}</p>

    <ListGroup label={t('ir_tools.capture_mode')}>
      <ListRow title={t('ir_tools.capture_mode')}>
        {#snippet trailing()}
          <span class="controls">
            <StatusDot
              tone={on ? 'live' : 'inactive'}
              label={t(on ? 'ir_tools.capture_on' : 'ir_tools.capture_off')}
            />
            <Button
              size="small"
              variant="tonal"
              loading={busy}
              disabled={hub.connection === 'unreachable'}
              onclick={() => void setMode(!on)}
            >
              {t(on ? 'ir_tools.capture_stop' : 'ir_tools.capture_start')}
            </Button>
          </span>
        {/snippet}
      </ListRow>
    </ListGroup>
    <!-- While this screen turns it on, the event may come before the answer. -->
    {#if on && !startedHere && !busy}<p class="note">{t('ir_tools.capture_held_elsewhere')}</p>{/if}
    {#if failure}<p class="error" role="alert">{failure}</p>{/if}
    {#if receiverError}
      <Banner tone="warning" message={t('ir_tools.receiver_error', { error: receiverError })} />
    {/if}

    <section class="signals">
      <div class="signals-head">
        <SectionLabel
          label={t('ir_tools.signals', { count: signals.length })}
          id="capture-signals-label"
        />
        <Button
          size="small"
          variant="text"
          disabled={signals.length === 0}
          onclick={() => (signals = [])}
        >
          {t('ir_tools.clear')}
        </Button>
      </div>
      {#if signals.length === 0}
        <p class="empty">{t(on ? 'ir_tools.press_a_key' : 'ir_tools.start_to_listen')}</p>
      {:else}
        <ol class="list" aria-labelledby="capture-signals-label">
          {#each signals as signal (signal.number)}
            <li class="signal">
              <p class="title">{t('ir_tools.signal', { number: signal.number })}</p>
              <p class="details">{signalDetails(signal)}</p>
              <CodeBlock
                label={t('ir_tools.signal_timings', { number: signal.number })}
                text={signal.timings.join(', ')}
                copy={{
                  label: t('ir_tools.copy'),
                  done: t('ir_tools.copied'),
                  failed: t('ir_tools.copy_failed'),
                }}
              />
            </li>
          {/each}
        </ol>
      {/if}
    </section>
  </div>
{/if}

<style>
  .screen {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .intro,
  .note,
  .empty {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
  }

  .controls {
    display: inline-flex;
    align-items: center;
    gap: var(--space-3);
  }

  .error {
    margin: 0;
    color: var(--error);
    font-size: var(--size-label);
  }

  .signals-head {
    display: flex;
    align-items: flex-end;
    justify-content: space-between;
    gap: var(--space-2);
  }

  .list {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    margin: var(--space-2) 0 0;
    padding: 0;
    list-style: none;
  }

  .signal {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    padding: var(--space-3) var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .title {
    margin: 0;
    color: var(--text);
    font-weight: 600;
  }

  .details {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
  }
</style>
