<script lang="ts">
  import Disclosure from '../../../lib/components/Disclosure.svelte';
  import SelectField, { type SelectOption } from '../../../lib/components/SelectField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { ActivityStep, Device } from '../../../lib/services/types';
  import { canWait, hasLostWait, resend, rulesText, stepRules, withRule } from '../step-rules';

  /**
   * When a command step is done and what its failure does (docs/UI_DESIGN.md 7.4), folded under a
   * line that says what was chosen. Only what does something for the step's command is offered; a
   * stored rule that is not (of a later version, or `ask`, which the app cannot answer yet) stays
   * and is shown as it is.
   */
  interface Props {
    step: ActivityStep;
    device: Device | undefined;
    /** The step runs in the background, after the Switched point. */
    background: boolean;
    /** The step is one of the device's own turn-on or turn-off steps. */
    powerSteps: boolean;
    unfolded: boolean;
    onchange: (step: ActivityStep) => void;
  }

  let { step, device, background, powerSteps, unfolded = $bindable(), onchange }: Props = $props();

  // `sent` and `timed` run as no rule does: both show as the default, and are kept until changed.
  const complete = $derived(
    step.complete === 'sent' || step.complete === 'timed' ? '' : (step.complete ?? ''),
  );
  const onFail = $derived(step.on_fail ?? '');
  const wait = $derived(canWait(step, device));
  const again = $derived(resend(step, device, powerSteps));

  /** The options offered, and the stored value when it is not one of them. */
  function options(offered: SelectOption[], kept: SelectOption[], value: string): SelectOption[] {
    if (offered.some((option) => option.value === value)) return offered;
    return [...offered, kept.find((option) => option.value === value) ?? { value, label: value }];
  }

  const ackedOption = $derived({ value: 'acked', label: t('activity_editor.done_acked') });
  const retryOption = $derived({ value: 'retry', label: t('activity_editor.fail_retry') });
  const doneOptions = $derived(
    options(
      [{ value: '', label: t('activity_editor.done_sent') }, ...(wait ? [ackedOption] : [])],
      [ackedOption, { value: 'verified', label: t('activity_editor.done_verified') }],
      complete,
    ),
  );
  const failOptions = $derived(
    options(
      [
        { value: '', label: t('activity_editor.fail_go_on') },
        ...(again === 'never' ? [] : [retryOption]),
        { value: 'abort', label: t('activity_editor.fail_abort') },
      ],
      [retryOption, { value: 'ask', label: t('activity_editor.fail_ask') }],
      onFail,
    ),
  );

  const doneError = $derived(
    hasLostWait(step, device) ? t('activity_editor.done_acked_never') : undefined,
  );
  // The error shows in the folded line too: the Hub can refuse to save the sequence for it.
  const title = $derived(
    doneError ?? (rulesText(stepRules(step, device, powerSteps)) || t('activity_editor.rules')),
  );
  const failHint = $derived.by(() => {
    const hints: string[] = [];
    if (onFail === 'retry') {
      hints.push(
        again === 'never'
          ? t('activity_editor.fail_retry_never')
          : again === 'state'
            ? t('activity_editor.fail_retry_state')
            : t('activity_editor.fail_retry_hint'),
      );
    }
    if (onFail === 'ask') hints.push(t('activity_editor.fail_ask_hint'));
    if (onFail === 'abort') {
      hints.push(
        t(background ? 'activity_editor.fail_abort_background' : 'activity_editor.fail_abort_hint'),
      );
    }
    if (onFail !== '' && wait && complete !== 'acked' && complete !== 'verified') {
      hints.push(t('activity_editor.fail_late'));
    }
    return hints.join(' ') || undefined;
  });
</script>

<Disclosure {title} bind:open={unfolded}>
  <div class="rules">
    {#if doneOptions.length > 1}
      <SelectField
        label={t('activity_editor.done_when')}
        options={doneOptions}
        value={complete}
        hint={complete === 'acked' ? t('activity_editor.done_acked_hint') : undefined}
        error={doneError}
        onchange={(value) => onchange(withRule(step, 'complete', value))}
      />
    {:else}
      <p class="note">{t('activity_editor.done_no_answer')}</p>
    {/if}
    <SelectField
      label={t('activity_editor.if_it_fails')}
      options={failOptions}
      value={onFail}
      hint={failHint}
      onchange={(value) => onchange(withRule(step, 'on_fail', value))}
    />
  </div>
</Disclosure>

<style>
  .rules {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .note {
    margin: 0;
    font-size: var(--size-subtitle);
    color: var(--text-variant);
  }
</style>
