<script lang="ts">
  import { untrack } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import {
    fixActivityDevice,
    getActivityHelp,
    resendActivity,
    type ActivityHelpDevice,
  } from '../../lib/services/activities';
  import type { ActivityControl } from '../../lib/services/activity-control.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import { deviceFixes, fixError, type DeviceFix } from './fixes';
  import { resentMessage } from './transition';

  /**
   * What the Fix it sheet holds (docs/UI_DESIGN.md 7.3): the start sequence again, then the fixes
   * of each device with what its state says. It stays open after a fix: the state shows whether
   * it worked, and another may be needed.
   */
  interface Props {
    /** The running activity. */
    activityId: string;
    control: Pick<ActivityControl, 'dismissFailure'>;
    hub: Pick<HubStore, 'activityState' | 'deviceStates'>;
    http: Pick<HubHttpClient, 'get' | 'post'>;
    /** Sending the whole sequence again is for admins (docs/API.md 11.5). */
    canResend: boolean;
  }

  let { activityId, control, hub, http, canResend }: Props = $props();

  const uid = $props.id();
  let devices = $state.raw<ActivityHelpDevice[] | null>(null);
  let loadError = $state<string | null>(null);
  /** The button whose request runs: one at a time, as the Hub takes them. */
  let pending = $state<string | null>(null);
  let result = $state<{ text: string; failed: boolean } | null>(null);
  let reads = 0;

  const cards = $derived(
    (devices ?? [])
      .map((device) => ({ device, fixes: deviceFixes(device) }))
      .filter(({ fixes }) => fixes.length > 0),
  );

  async function load(): Promise<void> {
    const read = (reads += 1);
    try {
      const list = await getActivityHelp(http, activityId);
      if (read !== reads) return;
      devices = list.devices;
      loadError = null;
    } catch (error) {
      if (read === reads) loadError = fixError(error);
    }
  }

  /** The part of the devices' states the list is made of: a new volume or title changes no fix. */
  const observed = $derived(
    JSON.stringify(
      Object.values(hub.deviceStates).map(({ device, power, input }) => [device, power, input]),
    ),
  );

  // Read on opening, then again when a device's power or input changes and with each step of the
  // Hub's own state, the end of a power fix included.
  $effect(() => {
    void observed;
    void hub.activityState;
    untrack(() => void load());
  });

  async function run(id: string, request: () => Promise<string>): Promise<void> {
    if (pending !== null) return;
    pending = id;
    result = null;
    try {
      result = { text: await request(), failed: false };
    } catch (error) {
      result = { text: fixError(error), failed: true };
    } finally {
      pending = null;
    }
    void load();
  }

  const resend = () =>
    run('resend', async () => {
      const { toggleDevices } = await resendActivity(http, activityId);
      control.dismissFailure();
      return resentMessage(toggleDevices);
    });

  const send = (device: ActivityHelpDevice, { fix }: DeviceFix) =>
    run(`${device.id}-${fix}`, async () => {
      const { state } = await fixActivityDevice(http, device.id, fix);
      return t(state === 'nothing_to_send' ? 'fix_it.nothing_to_send' : 'fix_it.sent', {
        device: device.name,
      });
    });
</script>

<div class="fix-it">
  {#if canResend}
    <Button loading={pending === 'resend'} onclick={() => void resend()}>
      {t('fix_it.resend')}
    </Button>
  {/if}
  {#if loadError}
    <Banner
      tone="warning"
      message={loadError}
      action={{ label: t('actions.retry'), onclick: () => void load() }}
    />
  {:else if devices === null}
    <p class="note">{t('app.loading')}</p>
  {:else if cards.length === 0}
    <p class="note">{t('fix_it.none')}</p>
  {/if}
  {#each cards as { device, fixes } (device.id)}
    <section class="device" aria-labelledby={`${uid}-${device.id}`}>
      <h3 id={`${uid}-${device.id}`}>{device.name}</h3>
      {#each fixes as fix (fix.fix)}
        {@const id = `${device.id}-${fix.fix}`}
        <div class="fix" class:settled={fix.needed === false}>
          <Button
            variant={fix.needed ? 'tonal' : 'outlined'}
            loading={pending === id}
            context={`${uid}-${device.id}`}
            aria-describedby={`${uid}-${id}`}
            onclick={() => void send(device, fix)}
          >
            {fix.label}
          </Button>
          <span id={`${uid}-${id}`} class="hint">{fix.hint}</span>
        </div>
      {/each}
    </section>
  {/each}
  <p class="result" class:failed={result?.failed} role="status">{result?.text ?? ''}</p>
</div>

<style>
  .fix-it {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .device {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-4);
    border: 1px solid var(--divider);
    border-radius: var(--radius-card);
  }

  h3 {
    margin: 0;
    font-size: var(--size-row);
    font-weight: 500;
    overflow-wrap: anywhere;
  }

  .fix {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-1) var(--space-3);
  }

  /* Dimmed by its colour, not by opacity: the state can be wrong, so it stays readable. */
  .settled > :global(.button) {
    border-color: var(--divider);
    color: var(--text-variant);
  }

  .note,
  .result {
    margin: 0;
  }

  .note,
  .hint {
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  /* In view whichever device was fixed: a long list scrolls behind it. */
  .result {
    position: sticky;
    bottom: 0;
    background: var(--card);
  }

  .result:not(:empty) {
    padding-block: var(--space-2);
  }

  .result.failed {
    color: var(--error);
  }
</style>
