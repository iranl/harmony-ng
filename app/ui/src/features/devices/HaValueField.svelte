<script lang="ts">
  import SelectField, { type SelectOption } from '../../lib/components/SelectField.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { valueProblem, type HaValueSpec } from './ha-value';

  /**
   * The fixed value of a Home Assistant slider or select in a binding or a step (docs/API.md
   * 12.4): a percentage for a slider, one of the options for a select. Nothing for any other
   * command. A binding without a value, or with an option the catalog does not offer right now,
   * is saved, and the Hub sends nothing for it: the field says so rather than refusing the save.
   */
  interface Props {
    spec: HaValueSpec | null;
    /** The field's text: a slider's percentage, a select's option; empty for none. */
    value: string | number;
    onchange?: (value: string) => void;
  }

  let { spec, value = $bindable(), onchange }: Props = $props();

  const text = $derived(String(value ?? '').trim());
  const problem = $derived(valueProblem(spec, text));
  const error = $derived(
    problem === 'missing'
      ? t('ha_value.missing')
      : problem === 'range'
        ? t('ha_value.range')
        : problem === 'option'
          ? t('ha_value.not_an_option', { value: text })
          : undefined,
  );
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

{#if spec?.kind === 'slider'}
  <TextField
    type="number"
    label={t('ha_value.level')}
    hint={t('ha_value.level_hint')}
    min={0}
    max={100}
    step="0.1"
    bind:value
    {error}
    oninput={(event: Event & { currentTarget: HTMLInputElement }) =>
      onchange?.(event.currentTarget.value)}
  />
{:else if spec?.kind === 'select'}
  <SelectField
    label={t('ha_value.option')}
    {options}
    value={text}
    {error}
    onchange={(picked) => {
      value = picked;
      onchange?.(picked);
    }}
  />
{/if}
