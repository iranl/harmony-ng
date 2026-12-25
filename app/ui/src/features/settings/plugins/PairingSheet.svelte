<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import QrCode from '../../../lib/components/QrCode.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { pairPlugin } from '../../../lib/services/plugins';
  import type { PluginPairing, PluginPairStatus } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * "Pair with TV" from a plugin card or the device wizard (docs/UI_INVENTORY.md 7.1.04, 15.03;
   * docs/PLUGINS.md, Pairing Protocol). A `pin_display` pairing asks for the code the device
   * shows; `confirm` (accept on the device) and `listen` (the plugin finds its device) run on the
   * Hub while this polls.
   */
  interface Props {
    http: HubHttpClient;
    open: boolean;
    pluginId: string;
    name: string;
    pairing: PluginPairing;
    onclose: () => void;
    /** The address the host field opens with, such as the one typed in the device's settings. */
    initialHost?: string;
    /** The port the pairing request sends, such as the one typed in the device's settings. */
    initialPort?: string | number;
    /** Label of the optional port field, when the plugin declares a `port` config field. */
    portLabel?: string;
    /** Gets what the plugin learned (an address, a key) for the device's settings. */
    onpaired?: (config: Record<string, string | number | boolean>) => void;
    /** The wait between two status reads of a `confirm` or `listen` pairing. */
    pollMs?: number;
  }

  let {
    http,
    open,
    pluginId,
    name,
    pairing,
    onclose,
    initialHost = '',
    initialPort,
    portLabel,
    onpaired,
    pollMs = 1000,
  }: Props = $props();

  type Step = 'start' | 'pin' | 'waiting' | 'done';
  let step = $state<Step>('start');
  let host = $state('');
  let port = $state('');
  let pin = $state('');
  let busy = $state(false);
  let error = $state('');
  let status = $state.raw<PluginPairStatus | null>(null);
  let secondsLeft = $state(0);
  // Bumped when the sheet closes or starts again: a poll of an older run stops.
  let run = 0;

  const kind = $derived(pairing.type ?? 'pin_display');
  const needsHost = $derived(pairing.requires_host ?? kind !== 'listen');
  const pinLength = $derived(pairing.pin_length ?? 6);

  $effect(() => {
    if (!open) return;
    step = 'start';
    // The address typed in the device's settings, when there is one; else the last one typed.
    const typed = untrack(() => initialHost);
    if (typed) host = typed;
    const typedPort = untrack(() => initialPort);
    if (typedPort !== undefined) port = String(typedPort).trim();
    pin = '';
    error = '';
    status = null;
    return () => (run += 1);
  });

  function failed(reply: PluginPairStatus): boolean {
    if (reply.ok !== false && reply.stage !== 'error') return false;
    error = t('plugins.pair_failed', { error: reply.message ?? '' });
    return true;
  }

  async function ask(request: Parameters<typeof pairPlugin>[2]): Promise<PluginPairStatus | null> {
    busy = true;
    error = '';
    try {
      return await pairPlugin(http, pluginId, request);
    } catch (caught) {
      error = t('plugins.pair_failed', { error: errorMessage(caught) });
      return null;
    } finally {
      busy = false;
    }
  }

  function parsePort(raw: string): number | undefined {
    const text = raw.trim();
    if (!/^\d+$/.test(text)) return undefined;
    const value = Number(text);
    return Number.isInteger(value) && value >= 1 && value <= 65535 ? value : undefined;
  }

  async function start(): Promise<void> {
    if (needsHost && !host.trim()) {
      error = t('plugins.pair_host_needed');
      return;
    }
    const portNumber = parsePort(port);
    if (portLabel && port.trim() && portNumber === undefined) {
      error = t('plugins.pair_port_invalid');
      return;
    }
    const current = ++run;
    const reply = await ask({
      action: 'start',
      ...(needsHost ? { host: host.trim() } : {}),
      ...(portNumber !== undefined ? { port: portNumber } : {}),
    });
    if (!reply || failed(reply) || current !== run) return;
    if (reply.stage === 'done') finish(reply);
    else if (kind === 'pin_display') step = 'pin';
    else await poll(current, reply);
  }

  async function verify(): Promise<void> {
    if (pin.trim().length !== pinLength) {
      error = t('plugins.pair_pin_length', { count: pinLength });
      return;
    }
    const portNumber = parsePort(port);
    const reply = await ask({
      action: 'pin',
      host: host.trim(),
      pin: pin.trim().toUpperCase(),
      ...(portNumber !== undefined ? { port: portNumber } : {}),
    });
    if (reply && !failed(reply)) finish(reply);
  }

  /** Reads the status every second until the plugin ends, as long as the Hub said it runs. */
  async function poll(current: number, first: PluginPairStatus): Promise<void> {
    step = 'waiting';
    status = first;
    const end = Date.now() + ((first.timeout_s ?? pairing.timeout_s ?? 30) + 2) * 1000;
    for (;;) {
      secondsLeft = Math.max(0, Math.round((end - Date.now()) / 1000));
      if (secondsLeft === 0) {
        error = t('plugins.pair_timeout');
        step = 'start';
        return;
      }
      await new Promise((resolve) => setTimeout(resolve, pollMs));
      if (current !== run) return;
      const reply = await pairPlugin(http, pluginId, { action: 'status' }).catch(
        (caught: unknown): PluginPairStatus => ({
          ok: false,
          message: errorMessage(caught),
        }),
      );
      if (current !== run) return;
      if (failed(reply)) {
        step = 'start';
        return;
      }
      if (reply.stage === 'done') return finish(reply);
      status = reply;
    }
  }

  function finish(reply: PluginPairStatus): void {
    status = reply;
    step = 'done';
    if (reply.config) onpaired?.(reply.config);
  }
</script>

<Sheet
  {open}
  title={pairing.title || t('plugins.pair_title', { name })}
  closeLabel={t('actions.close')}
  {onclose}
>
  <div class="body">
    {#if step === 'start'}
      <p class="text">{pairing.instructions || t('plugins.pair_instructions')}</p>
      {#if needsHost}
        <TextField
          label={pairing.host_label || t('plugins.pair_host')}
          bind:value={host}
          inputmode="url"
          autocomplete="off"
        />
      {/if}
      {#if portLabel}
        <TextField label={portLabel} bind:value={port} inputmode="numeric" autocomplete="off" />
      {/if}
    {:else if step === 'pin'}
      <p class="text">{pairing.prompt || t('plugins.pair_prompt')}</p>
      <TextField
        label={t('plugins.pair_code')}
        bind:value={pin}
        maxlength={pinLength}
        autocomplete="one-time-code"
      />
    {:else if step === 'waiting'}
      <p class="text" role="status">
        {status?.message ||
          t(kind === 'confirm' ? 'plugins.pair_confirm_on_device' : 'plugins.pair_listening')}
        {t('plugins.pair_seconds_left', { count: secondsLeft })}
      </p>
    {:else}
      <p class="text" role="status">{status?.message || t('plugins.paired', { name })}</p>
      {#if status?.config}
        <dl class="found">
          {#each Object.entries(status.config) as [key, value] (key)}
            <dt>{key}</dt>
            <dd>{String(value)}</dd>
          {/each}
        </dl>
      {/if}
    {/if}

    {#if (step === 'waiting' || step === 'done') && typeof status?.qr === 'string'}
      <QrCode text={status.qr} label={t('plugins.pair_code')} />
    {/if}

    {#if error}<p class="error" role="alert">{error}</p>{/if}

    <div class="buttons">
      {#if step === 'start'}
        <Button loading={busy} onclick={() => void start()}>
          {pairing.button_label || t('plugins.pair_start')}
        </Button>
      {:else if step === 'pin'}
        <Button variant="tonal" disabled={busy} onclick={() => (step = 'start')}>
          {t('actions.back')}
        </Button>
        <Button loading={busy} onclick={() => void verify()}>{t('plugins.pair_verify')}</Button>
      {:else}
        <Button variant={step === 'done' ? 'filled' : 'tonal'} onclick={onclose}>
          {t(step === 'done' ? 'plugins.pair_done' : 'actions.cancel')}
        </Button>
      {/if}
    </div>
  </div>
</Sheet>

<style>
  .body {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .text,
  .error {
    margin: 0;
  }

  .error {
    color: var(--error);
  }

  .found {
    display: grid;
    grid-template-columns: auto 1fr;
    gap: var(--space-1) var(--space-3);
    margin: 0;
    font-size: var(--size-caption);
  }

  .found dd {
    margin: 0;
    font-family: var(--font-mono);
  }

  .buttons {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
  }
</style>
