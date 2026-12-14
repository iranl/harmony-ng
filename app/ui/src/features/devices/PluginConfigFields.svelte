<script lang="ts">
  import SwitchRow from '../../lib/components/SwitchRow.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { PluginConfigField } from '../../lib/services/types';
  import { fieldType, isBooleanField, type ConfigValue } from './plugin-config';

  /**
   * A plugin's device settings (docs/PLUGINS.md, `config_fields`), one field each: a switch, a
   * hidden password, a number or text.
   */
  interface Props {
    fields: readonly PluginConfigField[];
    values: Readonly<Record<string, ConfigValue>>;
    onchange: (key: string, value: ConfigValue) => void;
  }

  let { fields, values, onchange }: Props = $props();

  const text = (key: string) => {
    const value = values[key];
    return typeof value === 'string' ? value : '';
  };
</script>

{#each fields as field (field.key)}
  {@const label = field.label || field.key}
  {#if isBooleanField(field)}
    <SwitchRow
      {label}
      checked={values[field.key] === true}
      onchange={(on) => onchange(field.key, on)}
    />
  {:else if fieldType(field) === 'password'}
    <TextField
      type="password"
      {label}
      bind:value={() => text(field.key), (value) => onchange(field.key, String(value ?? ''))}
      placeholder={field.placeholder}
      autocomplete="off"
      showPasswordLabel={t('actions.show_password')}
      hidePasswordLabel={t('actions.hide_password')}
    />
  {:else}
    <!-- A number field gives null while what is typed is not a number. -->
    <TextField
      type={fieldType(field) === 'number' ? 'number' : 'text'}
      {label}
      bind:value={() => text(field.key), (value) => onchange(field.key, String(value ?? ''))}
      placeholder={field.placeholder}
      autocomplete="off"
    />
  {/if}
{/each}
