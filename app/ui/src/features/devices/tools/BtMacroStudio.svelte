<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import {
    BT_SCRIPT_MAX_BYTES,
    saveBtMacro,
    type BluetoothHttp,
    type BtSocket,
  } from '../../../lib/services/bluetooth';
  import type { Device } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import {
    BtMacroRun,
    DEFAULT_GAP_MS,
    parseBtScript,
    WAIT_MAX_MS,
    type BtScriptError,
  } from './bt-macro.svelte';

  /**
   * The macro studio (UI_INVENTORY 9.07, 9.08): a script of `TEXT`, `KEY` and `WAIT` lines, the
   * gap between its steps, Run and Stop on the chosen host, and Save as a command of a device.
   */
  interface Props {
    script: string;
    ws: BtSocket;
    http: BluetoothHttp;
    /** The chosen host; the Hub's default one when undefined. */
    host: string | undefined;
    devices: readonly Device[];
    /** Whether this account may save commands (the admin role). */
    canSave: boolean;
    /** A save went through: the device list is read again. */
    onsaved: () => void;
  }

  let { script = $bindable(), ws, http, host, devices, canSave, onsaved }: Props = $props();

  const uid = $props.id();

  // One run for the screen's life: leaving it stops the run.
  // svelte-ignore state_referenced_locally
  const run = new BtMacroRun(ws);
  $effect(() => () => run.stop());

  let gap = $state(String(DEFAULT_GAP_MS));
  const gapMs = $derived(Number(gap));
  const gapValid = $derived(/^\d+$/.test(gap) && gapMs <= WAIT_MAX_MS);
  const parsed = $derived(parseBtScript(script));
  const steps = $derived(Array.isArray(parsed) ? parsed : null);
  const scriptError = $derived(
    script.trim() && !Array.isArray(parsed) ? describe(parsed) : undefined,
  );
  const tooLong = $derived(new TextEncoder().encode(script.trim()).length > BT_SCRIPT_MAX_BYTES);

  function describe(error: BtScriptError): string {
    if (error.reason === 'empty') return t('bt_tool.script_empty');
    if (error.reason === 'chars') {
      return t('bt_tool.script_chars', { line: error.line, chars: error.chars.join(' ') });
    }
    const messages = {
      syntax: 'bt_tool.script_syntax',
      wait: 'bt_tool.script_wait',
      key: 'bt_tool.script_key',
      text: 'bt_tool.script_text',
    } as const;
    return t(messages[error.reason], { line: error.line });
  }

  const progress = $derived.by(() => {
    if (run.running) return t('bt_tool.run_step', { step: run.step, total: run.total });
    const outcome = run.outcome;
    if (!outcome) return '';
    if (outcome.kind === 'done') return t('bt_tool.run_done');
    if (outcome.kind === 'stopped') return t('bt_tool.run_stopped');
    return t('bt_tool.run_failed', { step: outcome.step, error: outcome.error });
  });

  let deviceId = $state('');
  const saveDevice = $derived(devices.find(({ id }) => id === deviceId) ?? devices[0]);
  let name = $state('');
  let saving = $state(false);

  async function save(event: SubmitEvent): Promise<void> {
    event.preventDefault();
    if (!saveDevice || !steps || tooLong || !name.trim() || saving) return;
    saving = true;
    try {
      await saveBtMacro(http, saveDevice.id, name.trim(), script.trim());
      appSnackbar().show(t('bt_tool.saved', { name: name.trim(), device: saveDevice.name }));
      name = '';
      onsaved();
    } catch (error) {
      appSnackbar().show(t('bt_tool.save_failed', { error: errorMessage(error) }));
    } finally {
      saving = false;
    }
  }
</script>

<section class="studio" aria-labelledby={uid}>
  <SectionLabel id={uid} label={t('bt_tool.studio')} />
  <TextField
    label={t('bt_tool.script')}
    rows={8}
    code
    bind:value={script}
    hint={t('bt_tool.script_hint')}
    error={scriptError ??
      (tooLong ? t('bt_tool.script_too_long', { max: BT_SCRIPT_MAX_BYTES }) : undefined)}
  />
  <div class="run">
    <TextField
      label={t('bt_tool.gap')}
      type="number"
      inputmode="numeric"
      min="0"
      max={WAIT_MAX_MS}
      bind:value={gap}
      error={gapValid ? undefined : t('bt_tool.gap_range', { max: WAIT_MAX_MS })}
    />
    {#if run.running}
      <Button variant="tonal" onclick={() => run.stop()}>{t('bt_tool.stop')}</Button>
    {:else}
      <Button
        disabled={!steps || !gapValid}
        onclick={() => steps && void run.start(steps, gapMs, host)}
      >
        {t('bt_tool.run')}
      </Button>
    {/if}
  </div>
  <p class="progress" role="status">{progress}</p>

  {#if canSave && devices.length > 0}
    <form class="save" onsubmit={save}>
      <SectionLabel level={3} label={t('bt_tool.save_title')} />
      <p class="hint">{t('bt_tool.save_hint')}</p>
      <SelectField
        label={t('bt_tool.save_device')}
        options={devices.map(({ id, name: label }) => ({ value: id, label }))}
        value={saveDevice?.id ?? ''}
        onchange={(value) => (deviceId = value)}
      />
      <TextField label={t('bt_tool.save_name')} bind:value={name} autocomplete="off" />
      <div class="actions">
        <Button type="submit" disabled={!steps || tooLong || !name.trim()} loading={saving}>
          {t('bt_tool.save')}
        </Button>
      </div>
    </form>
  {/if}
</section>

<style>
  .studio,
  .save {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .save {
    margin-top: var(--space-4);
  }

  .run {
    display: flex;
    align-items: flex-start;
    gap: var(--space-3);
  }

  .run > :global(:first-child) {
    flex: 1;
  }

  .run > :global(button) {
    margin-top: var(--space-6);
  }

  .progress,
  .hint {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
  }
</style>
