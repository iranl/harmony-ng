<script lang="ts">
  import { onDestroy, untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import SelectField, { type SelectGroup } from '../../../lib/components/SelectField.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import { formatNumber, t } from '../../../lib/i18n/index.svelte';
  import type { BluetoothHttp } from '../../../lib/services/bluetooth';
  import { commandOf } from '../../../lib/services/devices';
  import type { Device } from '../../../lib/services/types';
  import { BtCalibration } from './bt-calibration.svelte';

  /**
   * Measures how long the device takes to accept the Hub after its wake command, and offers the
   * delay to wait (docs/UI_INVENTORY.md 7.2.11). Applying it fills the form; Save stores it.
   */
  interface Props {
    open: boolean;
    /** The host the device's keys go to. */
    addr: string;
    /** The Hub is connected to the host now: the measure needs it disconnected first. */
    connected: boolean;
    /** The commands that can wake the device, by device. */
    triggers: SelectGroup[];
    /** The trigger the form holds, `<deviceId>:<command>` or ''. */
    trigger: string;
    devices: readonly Device[];
    http: BluetoothHttp;
    ondisconnect: () => void;
    onapply: (delay: number, trigger: string) => void;
    onclose: () => void;
  }

  let {
    open,
    addr,
    connected,
    triggers,
    trigger,
    devices,
    http,
    ondisconnect,
    onapply,
    onclose,
  }: Props = $props();

  // The client of the page that opened the sheet, which never passes another one.
  // svelte-ignore state_referenced_locally
  const calibration = new BtCalibration(http);
  // svelte-ignore state_referenced_locally
  let chosen = $state(trigger);
  const running = $derived(calibration.phase === 'running');
  const seconds = (ms: number) =>
    formatNumber(ms / 1000, { minimumFractionDigits: 1, maximumFractionDigits: 1 });

  // Each opening, and only an opening, starts afresh from the form's trigger. Both are untracked:
  // the reset reads the phase, so a measure that starts would reset itself, and a list read during
  // a measure gives the form a new trigger, which would end it.
  $effect.pre(() => {
    if (!open) return;
    untrack(() => {
      chosen = trigger;
      calibration.reset();
    });
  });

  onDestroy(() => calibration.stop());

  function start(): void {
    const split = chosen.indexOf(':');
    const device = devices.find((each) => each.id === chosen.slice(0, split));
    const command = device?.commands
      .map(commandOf)
      .find((each) => each.name === chosen.slice(split + 1));
    void calibration.start({
      addr,
      trigger: device && command ? { deviceId: device.id, command } : undefined,
    });
  }

  function close(): void {
    calibration.stop();
    onclose();
  }
</script>

<Sheet
  {open}
  title={t('device_settings.calibrate')}
  closeLabel={t('actions.close')}
  onclose={close}
>
  <div class="body">
    <p>{t('device_settings.calibrate_intro')}</p>
    <SelectField
      label={t('device_settings.calibrate_trigger')}
      options={[{ value: '', label: t('device_settings.calibrate_no_trigger') }, ...triggers]}
      disabled={running}
      bind:value={chosen}
    />
    {#if connected && !running}
      <p class="note">{t('device_settings.calibrate_connected')}</p>
      <div><Button variant="outlined" onclick={ondisconnect}>{t('bt.disconnect')}</Button></div>
    {/if}

    <p class="timer" role="timer" aria-label={t('device_settings.calibrate_elapsed')}>
      {t('device_settings.seconds_value', { value: seconds(calibration.elapsedMs) })}
    </p>
    <div role="status">
      {#if running}
        <p>{t('device_settings.calibrate_waiting')}</p>
      {:else if calibration.phase === 'done'}
        <p>
          {t('device_settings.calibrate_done', {
            seconds: seconds(calibration.elapsedMs),
            delay: calibration.suggested,
          })}
        </p>
      {:else if calibration.phase === 'timeout'}
        <p class="error">{t('device_settings.calibrate_timeout')}</p>
      {:else if calibration.phase === 'failed'}
        <p class="error">{t('device_settings.calibrate_failed', { error: calibration.error })}</p>
      {/if}
      {#if calibration.phase !== 'failed' && calibration.error}
        <p class="error">
          {t('device_settings.calibrate_trigger_failed', { error: calibration.error })}
        </p>
      {/if}
    </div>

    <div class="actions">
      {#if running}
        <Button variant="outlined" onclick={() => calibration.stop()}>{t('actions.cancel')}</Button>
      {:else if calibration.phase === 'done'}
        <Button variant="text" onclick={close}>{t('device_settings.calibrate_keep')}</Button>
        <Button onclick={() => onapply(calibration.suggested, chosen)}>
          {t('device_settings.calibrate_apply', { delay: calibration.suggested })}
        </Button>
      {:else}
        <Button disabled={connected} onclick={start}>{t('device_settings.calibrate_start')}</Button>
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

  p {
    margin: 0;
    line-height: 1.5;
  }

  .note {
    color: var(--text-variant);
  }

  .timer {
    font-size: var(--size-card-title);
    font-variant-numeric: tabular-nums;
  }

  .error {
    color: var(--error);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
  }
</style>
