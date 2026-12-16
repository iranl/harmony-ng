<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import {
    BT_SCRIPT_MAX_BYTES,
    saveBtMacro,
    type BluetoothHttp,
    type BtHub,
  } from '../../../lib/services/bluetooth';
  import { commandOf } from '../../../lib/services/devices';
  import type { Device } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { deviceHost } from '../../remote/bt-keys';
  import {
    btScriptOf,
    BtMacroRun,
    DEFAULT_GAP_MS,
    macroBlocked,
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
    ws: BtHub;
    http: BluetoothHttp;
    /** What the steps go to: the chosen host, as the keyboard takes it; none, nothing runs. */
    target: Device | null;
    devices: readonly Device[];
    /** Whether this account may save commands (the admin role). */
    canSave: boolean;
    /** A save went through: the device list is read again. */
    onsaved: () => void;
  }

  let { script = $bindable(), ws, http, target, devices, canSave, onsaved }: Props = $props();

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
  const host = $derived(target ? deviceHost(target) : undefined);
  const blocked = $derived(
    steps && (target ? macroBlocked(steps, ws.btStatus, host) : ('no_host' as const)),
  );
  const BLOCKED = {
    not_connected: 'bt_tool.run_not_connected',
    no_keyboard: 'bt_tool.run_no_keyboard',
    ps3: 'bt_tool.run_ps3',
    no_host: 'bt_tool.no_host',
  } as const;
  const blockedMessage = $derived(blocked ? t(BLOCKED[blocked], { host: target?.name ?? '' }) : '');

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
    // Step 0: the run waits for a stopped run's text to be typed.
    if (run.running) {
      return run.step ? t('bt_tool.run_step', { step: run.step, total: run.total }) : '';
    }
    const outcome = run.outcome;
    if (!outcome) return '';
    if (outcome.kind === 'done') return t('bt_tool.run_done');
    if (outcome.kind === 'stopped') return t('bt_tool.run_stopped');
    if (outcome.kind === 'blocked') {
      const reason = t(BLOCKED[outcome.reason], { host: runHost });
      return t('bt_tool.run_failed', { step: outcome.step, error: reason });
    }
    const message = outcome.kind === 'failed' ? 'bt_tool.run_failed' : 'bt_tool.run_unsure';
    return t(message, { step: outcome.step, error: outcome.error });
  });

  /**
   * The status line: a run's progress, or how it failed, before why Run is off, which would hide
   * the step it ended on when its host went away. A run that ended well gives way to it.
   */
  const statusLine = $derived.by(() => {
    const ended = run.outcome?.kind;
    if (run.running || (ended && ended !== 'done' && ended !== 'stopped')) return progress;
    return blockedMessage || progress;
  });

  /** The host the run went to, by name: the screen may move to another when it goes away. */
  let runHost = $state('');

  function start(): void {
    if (!steps) return;
    runHost = target?.name ?? '';
    void run.start(steps, gapMs, host);
  }

  // How a run ended is about its script and host: another one forgets it.
  $effect(() => {
    void [script, host];
    untrack(() => run.forget());
  });

  let deviceId = $state('');
  const saveDevice = $derived(devices.find(({ id }) => id === deviceId) ?? devices[0]);
  let name = $state('');
  let saving = $state(false);
  let replacing = $state(false);

  /**
   * The device's command of that name, which the save would overwrite. `/bt/command` matches
   * the exact name on most devices, the name with case ignored on a Combined one (as its sender
   * does), the name as stored (no `<`, `>` or control character): this matches the widest way.
   * A saved macro may be replaced, after a confirmation; any other command never.
   */
  const existing = $derived(
    saveDevice?.commands
      .map(commandOf)
      .find((command) => sameCommandName(command.name, name.trim())),
  );
  const nameTaken = $derived(existing !== undefined && btScriptOf(existing) === undefined);

  function save(event: SubmitEvent): void {
    event.preventDefault();
    if (!saveDevice || !steps || tooLong || !name.trim() || nameTaken || saving) return;
    if (existing) replacing = true;
    else void store();
  }

  async function store(): Promise<void> {
    replacing = false;
    if (!saveDevice || !steps) return;
    saving = true;
    // A replaced macro keeps its name as stored: a device that is not Combined matches it exactly.
    const saveName = existing?.name ?? name.trim();
    try {
      await saveBtMacro(http, saveDevice.id, saveName, script.trim());
      appSnackbar().show(t('bt_tool.saved', { name: saveName, device: saveDevice.name }));
      name = '';
      onsaved();
    } catch (error) {
      appSnackbar().show(t('bt_tool.save_failed', { error: errorMessage(error) }));
    } finally {
      saving = false;
    }
  }

  function sameCommandName(a: string, b: string): boolean {
    // eslint-disable-next-line no-control-regex -- the Hub stores a name without them.
    const stored = (name: string) => name.replace(/[<>\u0000-\u001f\u007f]/g, '').toLowerCase();
    return stored(a) === stored(b);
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
      <Button disabled={!steps || !gapValid || !!blocked} onclick={start}>
        {t('bt_tool.run')}
      </Button>
    {/if}
  </div>
  <p class="progress" role="status">{statusLine}</p>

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
      <TextField
        label={t('bt_tool.save_name')}
        bind:value={name}
        autocomplete="off"
        error={nameTaken
          ? t('bt_tool.save_taken', { device: saveDevice?.name ?? '', name: name.trim() })
          : undefined}
      />
      <div class="actions">
        <Button
          type="submit"
          disabled={!steps || tooLong || !name.trim() || nameTaken}
          loading={saving}
        >
          {t('bt_tool.save')}
        </Button>
      </div>
    </form>
  {/if}
</section>

<Dialog
  open={replacing}
  title={t('bt_tool.replace_title', { name: existing?.name ?? '' })}
  message={t('bt_tool.replace_message', { device: saveDevice?.name ?? '' })}
  confirmLabel={t('bt_tool.replace')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void store()}
  oncancel={() => (replacing = false)}
/>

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
