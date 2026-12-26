<script lang="ts">
  import SelectField, { type SelectOption } from '../../lib/components/SelectField.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { formatNumber, t } from '../../lib/i18n/index.svelte';
  import {
    boundProblem,
    changeOf,
    changeText,
    type HaChange,
    type HaValueSpec,
    type Stored,
  } from './ha-value';

  /**
   * The fixed value of a Home Assistant slider or select in a binding or a step (docs/API.md
   * 12.4): a percentage for a slider, degrees for a thermostat's target, one of the options for a
   * select. A key may change a slider by a step instead, where the catalog says so. Nothing for any
   * other command. A binding without a value, or with an option the catalog
   * does not offer right now, is saved, and the Hub sends nothing for it: the field says so rather
   * than refusing the save.
   */
  interface Props {
    spec: HaValueSpec | null;
    /**
     * The field's text: a slider's percentage or degrees, its step ("by -5"), a select's option;
     * empty for none.
     */
    value: string | number;
    /** What the binding has stored for this command: its step is sent, whatever the range is now. */
    stored?: Stored | null;
    /** False where a slider is only ever set to a value: an activity step. */
    changes?: boolean;
    onchange?: (value: string) => void;
  }

  let { spec, value = $bindable(), stored, changes = true, onchange }: Props = $props();

  const text = $derived(String(value ?? '').trim());
  const problem = $derived(boundProblem(spec, text, stored));
  /** The step the key changes the slider by, null for a value it sets. */
  const change = $derived(changeOf(spec, text));
  const steps = $derived(spec?.kind === 'slider' && changes ? spec.by : undefined);
  const stepLimits = $derived({
    step: formatNumber(steps?.step ?? 1),
    max: formatNumber(steps?.max ?? 100),
    unit: steps?.unit ?? '',
  });
  /** A thermostat's target: its range, else undefined for a percentage. */
  const range = $derived(spec?.kind === 'slider' ? spec.range : undefined);
  const limits = $derived({
    low: formatNumber(range?.low ?? 0),
    high: formatNumber(range?.high ?? 100),
    step: formatNumber(range?.step ?? 0.1),
  });
  const error = $derived(
    problem === 'missing'
      ? t('ha_value.missing')
      : problem === 'range'
        ? range
          ? t('ha_value.degrees_range', limits)
          : t('ha_value.range')
        : problem === 'option'
          ? t('ha_value.not_an_option', { value: text })
          : problem === 'by_range'
            ? t('ha_value.by_range', stepLimits)
            : problem === 'no_by'
              ? t('ha_value.no_by')
              : undefined,
  );
  const ways = $derived<SelectOption[]>([
    { value: '', label: t('ha_value.set') },
    { value: '+', label: t('ha_value.increase') },
    { value: '-', label: t('ha_value.decrease') },
  ]);

  function put(next: string): void {
    value = next;
    onchange?.(next);
  }
  /** Another way starts with an empty amount; up and down keep the one typed. */
  function pickWay(way: string): void {
    put(way ? changeText({ sign: way as HaChange['sign'], amount: change?.amount ?? '' }) : '');
  }
  const options = $derived.by<SelectOption[]>(() => {
    if (spec?.kind !== 'select') return [];
    // "No value" first, so that a value can be cleared; then a stored one the catalog does not
    // offer right now, kept until another is picked (a source list can change while a media
    // player is off).
    const first = [{ value: '', label: t('ha_value.none') }];
    if (text !== '' && !spec.options.includes(text)) first.push({ value: text, label: text });
    return [...first, ...spec.options.map((option) => ({ value: option, label: option }))];
  });
</script>

{#if steps || change}
  <SelectField
    label={t('ha_value.way')}
    options={ways}
    value={change?.sign ?? ''}
    onchange={pickWay}
  />
{/if}
{#if change}
  <TextField
    type="number"
    label={steps ? t('ha_value.amount', { unit: steps.unit }) : t('ha_value.option')}
    hint={t('ha_value.amount_hint', stepLimits)}
    min={steps?.step}
    max={steps?.max}
    step={steps?.step ?? 'any'}
    value={change.amount}
    {error}
    oninput={(event: Event & { currentTarget: HTMLInputElement }) =>
      put(changeText({ sign: change.sign, amount: event.currentTarget.value }))}
  />
{:else if spec?.kind === 'slider'}
  <TextField
    type="number"
    label={range ? t('ha_value.degrees', { unit: range.unit }) : t('ha_value.level')}
    hint={range ? t('ha_value.degrees_hint', limits) : t('ha_value.level_hint')}
    min={range?.low ?? 0}
    max={range?.high ?? 100}
    step={range?.step ?? 0.1}
    bind:value
    {error}
    oninput={(event: Event & { currentTarget: HTMLInputElement }) =>
      onchange?.(event.currentTarget.value)}
  />
{:else if spec?.kind === 'select'}
  <SelectField label={t('ha_value.option')} {options} value={text} {error} onchange={put} />
{/if}
