<script lang="ts">
  import closeIcon from '@phosphor-icons/core/assets/regular/x.svg?raw';
  import Badge from '../../lib/components/Badge.svelte';
  import Announcer from '../../lib/components/Announcer.svelte';
  import Button from '../../lib/components/Button.svelte';
  import Disclosure from '../../lib/components/Disclosure.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import { formatNumber, t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { isPowerOffEntry, POWER_OFF_ID } from '../../lib/services/activities';
  import type { Activity, Device } from '../../lib/services/types';
  import { rulesText } from './step-rules';
  import {
    simulateTransition,
    type SimDeferred,
    type SimStep,
    type TransitionPlan,
  } from './transition-sim';

  /**
   * The transition preview of the legacy Activities page (docs/UI_INVENTORY.md 6.16): pick the
   * activity to leave and the one to start, then read what the switch sends by the Hub's rules,
   * when the remote and the app show the new activity, and what goes on in the background after.
   */
  interface Props {
    activities: readonly Activity[];
    devices: readonly Device[];
    /** Shows what each step waits for and what its failure does (capability `fsm`). */
    rules?: boolean;
  }

  let { activities, devices, rules = false }: Props = $props();

  const closePaths = phosphorPaths(closeIcon);
  const entries = $derived(activities.filter((activity) => !isPowerOffEntry(activity)));
  const powerOff = $derived({ value: POWER_OFF_ID, label: t('activities.power_off') });
  const choices = $derived(entries.map(({ id, name }) => ({ value: id, label: name })));

  const known = (id: string): boolean =>
    id === POWER_OFF_ID || entries.some((activity) => activity.id === id);
  // As in the legacy page: from Power off to the first activity until the user picks.
  let pickedFrom = $state(POWER_OFF_ID);
  let pickedTo = $state<string | null>(null);
  const fromId = $derived(known(pickedFrom) ? pickedFrom : POWER_OFF_ID);
  const toId = $derived(
    pickedTo !== null && known(pickedTo) ? pickedTo : (entries[0]?.id ?? POWER_OFF_ID),
  );

  /** The pair simulated; the plan follows the activities and devices as they change. */
  let shown = $state<{ from: string; to: string } | null>(null);
  let simulateButton = $state<HTMLButtonElement>();
  const result = $derived(
    shown && known(shown.from) && known(shown.to)
      ? { plan: simulateTransition(shown.from, shown.to, activities, devices) }
      : null,
  );

  const nameOf = (activity: Activity | null): string =>
    !activity || isPowerOffEntry(activity) ? t('activities.power_off') : activity.name;

  /** A device by its name, else its model, else its id; empty for the Hub itself. */
  function deviceName(id: string): string {
    const device = devices.find((each) => each.id === id);
    if (device) return device.name || device.model || t('transition.device_id', { id });
    return id && id !== '0' ? t('transition.device_id', { id }) : '';
  }

  const sec = (ms: number): string =>
    formatNumber(ms / 1000, { minimumFractionDigits: 1, maximumFractionDigits: 1 });

  function summaryOf(plan: TransitionPlan): string[] {
    return [
      t('transition.pair', { from: nameOf(plan.from), to: nameOf(plan.to) }),
      t('transition.steps', { count: plan.stepCount }),
      t('transition.switched_at', { sec: sec(plan.switchedAt), ms: formatNumber(plan.switchedAt) }),
      t('transition.end_at', { sec: sec(plan.endAt), ms: formatNumber(plan.endAt) }),
    ];
  }

  /** What a screen reader hears: the summary only, again only when it changes. */
  const announcement = $derived(
    !result ? '' : result.plan ? summaryOf(result.plan).join('. ') : t('transition.same'),
  );

  function close(): void {
    shown = null;
    simulateButton?.focus();
  }

  function phaseLabel(step: SimStep, plan: TransitionPlan): string {
    if (step.phase === 'exit') return t('transition.phase_exit', { name: nameOf(plan.from) });
    if (step.phase === 'enter') return t('transition.phase_enter', { name: nameOf(plan.to) });
    if (step.phase === 'warmup') return t('transition.phase_warmup');
    // A power phase names its device as the legacy did: by its name, else its id.
    const id = step.phaseDevice ?? '';
    const name = devices.find((each) => each.id === id)?.name || id;
    const key =
      step.phase === 'power-off' ? 'transition.phase_power_off' : 'transition.phase_power_on';
    return t(key, { name });
  }

  function stepText(step: SimStep): string {
    if (step.kind === 'if') return t('transition.condition_row');
    // A held key takes its hold, then its delay.
    const times = { delay: formatNumber(step.delay + step.hold), start: sec(step.start) };
    if (step.kind === 'delay') {
      return t('transition.wait', { ...times, end: sec(step.start + step.delay) });
    }
    const device = deviceName(step.deviceId);
    return device
      ? t('transition.send', { ...times, command: step.command, device })
      : t('transition.send_hub', { ...times, command: step.command });
  }

  function deferredText(step: SimDeferred): string {
    if (step.kind === 'if') return t('transition.condition_row');
    const values = { command: step.command, start: sec(step.at), ms: formatNumber(step.at) };
    const device = deviceName(step.deviceId);
    return device
      ? t('transition.send_deferred', { ...values, device })
      : t('transition.send_deferred_hub', values);
  }

  function sourceLabel(step: SimDeferred, plan: TransitionPlan): string {
    return step.source === 'stop'
      ? t('transition.source_stop', { name: nameOf(plan.from) })
      : t('transition.source_start', { name: nameOf(plan.to) });
  }

  /** A step waits for its confirmation or the device's state, which the times cannot count. */
  const waits = (plan: TransitionPlan): boolean =>
    [...plan.timeline, ...plan.deferred].some(
      (step) =>
        'rules' in step && step.rules?.some((rule) => rule === 'acked' || rule === 'verified'),
    );

  /** Steps are numbered across the main queue and the background queue, markers aside. */
  const firstDeferred = (plan: TransitionPlan): number => plan.stepCount - plan.deferred.length;
  function numbers(plan: TransitionPlan): number[] {
    let n = 0;
    return plan.timeline.map((entry) =>
      entry.kind === 'handover' || entry.kind === 'switched' ? 0 : ++n,
    );
  }
</script>

<Disclosure title={t('transition.title')}>
  <div class="simulator">
    <p class="hint">{t('transition.description')}</p>
    <p class="hint">{t('transition.left_out')}</p>
    <div class="pickers">
      <SelectField
        label={t('transition.from')}
        options={[powerOff, ...choices]}
        value={fromId}
        onchange={(value) => (pickedFrom = value)}
      />
      <SelectField
        label={t('transition.to')}
        options={[...choices, powerOff]}
        value={toId}
        onchange={(value) => (pickedTo = value)}
      />
    </div>
    <div>
      <Button
        variant="tonal"
        bind:element={simulateButton}
        onclick={() => (shown = { from: fromId, to: toId })}
      >
        {t('transition.simulate')}
      </Button>
      <!-- Present from the start, so that screen readers read the summary when it comes. -->
      <Announcer message={announcement} />
      {#if result}
        <div class="result">
          <div class="result-head">
            <h3>{t('transition.result')}</h3>
            <IconButton aria-label={t('actions.close')} variant="ghost" onclick={close}>
              {#snippet icon()}<Icon paths={closePaths} size={20} />{/snippet}
            </IconButton>
          </div>
          {#if result.plan === null}
            <p class="summary">{t('transition.same')}</p>
          {:else}
            {@const plan = result.plan}
            {@const numbered = numbers(plan)}
            {@const [pair, steps, switchedAt, endAt] = summaryOf(plan)}
            <p class="summary">
              <strong>{pair}</strong>
              <span>{steps}</span>
              <span class="switched-at">{switchedAt}</span>
              <span>{endAt}</span>
            </p>
            {#if rules && waits(plan)}<p class="summary">{t('transition.waits')}</p>{/if}
            <ol class="timeline">
              {#each plan.timeline as entry, index (index)}
                {#if entry.kind === 'switched'}
                  <li class="row switched">
                    <span class="text">
                      {t('transition.switched_row', {
                        name: nameOf(plan.to),
                        sec: sec(entry.start),
                        ms: formatNumber(entry.start),
                      })}
                    </span>
                    <Badge label={t('transition.switched')} active />
                  </li>
                {:else if entry.kind === 'handover'}
                  <li class="row handover">
                    <span class="text">
                      {t('transition.handover_row', {
                        name: nameOf(plan.from),
                        sec: sec(entry.start),
                      })}
                    </span>
                    <Badge label={t('transition.handover')} />
                  </li>
                {:else}
                  <li class="row">
                    <span class="text">
                      <span class="phase">{numbered[index]}. {phaseLabel(entry, plan)}</span>
                      {stepText(entry)}
                      {@render rulesOf(entry)}
                    </span>
                    <Badge
                      label={t(
                        entry.kind === 'delay'
                          ? 'transition.delay'
                          : entry.kind === 'if'
                            ? 'transition.condition'
                            : 'transition.command',
                      )}
                    />
                  </li>
                {/if}
              {/each}
            </ol>
            {#if plan.deferred.length > 0}
              <div class="deferred-head">
                <h4>{t('transition.deferred')}</h4>
                <Badge label={t('transition.deferred_count', { count: plan.deferred.length })} />
              </div>
              <ol class="timeline">
                {#each plan.deferred as step, index (index)}
                  <li class="row deferred">
                    <span class="text">
                      <span class="phase">
                        {firstDeferred(plan) + index + 1}. {sourceLabel(step, plan)}
                      </span>
                      {deferredText(step)}
                      {@render rulesOf(step)}
                    </span>
                    <Badge label={t('transition.deferred_badge')} />
                  </li>
                {/each}
              </ol>
            {/if}
          {/if}
        </div>
      {/if}
    </div>
  </div>
</Disclosure>

{#snippet rulesOf(step: SimStep | SimDeferred)}
  {#if rules && step.rules}<span class="rules">{rulesText(step.rules, step.condition)}</span>{/if}
{/snippet}

<style>
  .simulator {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .hint,
  .summary {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }

  .pickers {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(200px, 1fr));
    gap: var(--space-3);
  }

  .result {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    margin-top: var(--space-4);
  }

  .result-head,
  .deferred-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
  }

  h3,
  h4 {
    margin: 0;
    color: var(--text);
    font-size: var(--size-subtitle);
    font-weight: 500;
  }

  .summary {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-1) var(--space-3);
  }

  .summary strong {
    color: var(--text);
  }

  .switched-at {
    color: var(--primary);
    font-weight: 500;
  }

  .timeline {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    margin: 0;
    padding: 0;
    list-style: none;
  }

  .row {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    padding: var(--space-2) var(--space-3);
    border-left: 3px solid transparent;
    border-radius: var(--radius-chip);
    color: var(--text);
    font-size: var(--size-label);
  }

  /* The badge keeps its word whole; the text wraps instead. */
  .row > :global(:last-child) {
    flex: none;
    white-space: nowrap;
  }

  .text {
    min-width: 0;
    overflow-wrap: anywhere;
  }

  .phase,
  .rules {
    display: block;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .handover {
    border-left-color: var(--primary);
    background: var(--key);
  }

  .switched {
    margin: var(--space-2) 0;
    border-left-color: var(--running);
    background: var(--primary-container);
    color: var(--on-primary-container);
    font-weight: 500;
  }

  .deferred {
    border-left-color: var(--outline);
    background: var(--key);
  }
</style>
