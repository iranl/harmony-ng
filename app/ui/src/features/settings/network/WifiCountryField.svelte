<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { formatRegion, intlLocales, t } from '../../../lib/i18n/index.svelte';
  import { wifiCountryOptions } from './network-form';

  /**
   * The Wi-Fi country (legacy `#wifiCountrySelect`, docs/API.md 8.2): the channels the Hub may
   * use, such as 12 and 13 outside the US. Apply sets it alone; a new network tested or applied
   * with a new country tries both together.
   */
  interface Props {
    value: string;
    /** The Hub's country, `""` for the world default. */
    stored: string;
    /** The network form has changes too: its test or save takes the new country with it. */
    withNetwork: boolean;
    applying: boolean;
    disabled: boolean;
    onapply: () => void;
  }

  let { value = $bindable(), stored, withNetwork, applying, disabled, onapply }: Props = $props();

  const options = $derived([
    { value: '', label: t('network.country_world') },
    ...wifiCountryOptions(stored, formatRegion, intlLocales()),
  ]);
</script>

<div class="country">
  <SelectField
    label={t('network.country')}
    hint={t(
      withNetwork && value !== stored ? 'network.country_with_network' : 'network.country_hint',
    )}
    {options}
    {disabled}
    bind:value
  />
  <div class="apply">
    <Button
      size="small"
      variant="tonal"
      disabled={disabled || value === stored}
      loading={applying}
      onclick={onapply}
    >
      {t('network.country_apply')}
    </Button>
  </div>
</div>

<style>
  .country {
    margin-top: var(--space-4);
  }

  .apply {
    display: flex;
    justify-content: flex-end;
    margin-top: var(--space-1);
  }
</style>
