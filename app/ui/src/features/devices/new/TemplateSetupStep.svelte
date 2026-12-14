<script lang="ts">
  import Chip from '../../../lib/components/Chip.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import {
    setupFields,
    templateTransports,
    type DeviceTemplate,
    type TemplateField,
  } from '../../../lib/services/device-templates';
  import { setupErrors, type TemplateSetup } from './template-setup';

  /**
   * Finishing a template (docs/UI_INVENTORY.md 7.1.05): its instructions, the device's name, the
   * transports to keep and the fields its connections and commands need. A template is untrusted
   * text: it is only ever shown as text.
   */
  interface Props {
    template: DeviceTemplate;
    setup: TemplateSetup;
    /** Shows what is missing, once the user tried to create the device. */
    showErrors: boolean;
  }

  let { template, setup = $bindable(), showErrors }: Props = $props();

  const message = $derived(
    typeof template.setup?.message === 'string' ? template.setup.message.trim() : '',
  );
  const errors = $derived(showErrors ? setupErrors(template, setup) : { fields: {} });
  const fieldError = (field: TemplateField) => {
    const key = errors.fields[field.key];
    return key ? t(key) : undefined;
  };

  function toggle(key: string, on: boolean): void {
    setup.transports = on
      ? [...setup.transports, key]
      : setup.transports.filter((ticked) => ticked !== key);
  }
</script>

<div class="setup">
  <p class="title">{[template.name, template.model].filter(Boolean).join(' — ')}</p>
  {#if message}<p class="message">{message}</p>{/if}

  <TextField
    label={t('device_new.name')}
    bind:value={setup.name}
    autocomplete="off"
    placeholder={setup.defaultName}
    error={errors.name && t(errors.name)}
  />

  <section class="section">
    <SectionLabel id="template-transports-label" label={t('device_new.transports')} level={3} />
    <div class="chips" role="group" aria-labelledby="template-transports-label">
      {#each templateTransports(template) as transport (transport.key)}
        <Chip
          variant="filter"
          label={transport.label || transport.key.toUpperCase()}
          selected={setup.transports.includes(transport.key)}
          onchange={(on) => toggle(transport.key, on)}
        />
      {/each}
    </div>
    {#if errors.transports}<p class="error" role="alert">{t(errors.transports)}</p>{/if}
  </section>

  {#each setupFields(template) as field (field.key)}
    {@const label = field.required
      ? t('device_new.field_label_required', { label: field.label || field.key })
      : field.label || field.key}
    {#if field.type === 'password'}
      <TextField
        type="password"
        {label}
        bind:value={setup.typed[field.key]}
        placeholder={field.placeholder}
        autocomplete="off"
        showPasswordLabel={t('actions.show_password')}
        hidePasswordLabel={t('actions.hide_password')}
        error={fieldError(field)}
      />
    {:else}
      <TextField
        {label}
        bind:value={setup.typed[field.key]}
        placeholder={field.placeholder}
        inputmode={field.type === 'number' ? 'numeric' : undefined}
        autocomplete="off"
        error={fieldError(field)}
      />
    {/if}
  {/each}
</div>

<style>
  .setup {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .section {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .chips {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .title,
  .message,
  .error {
    margin: 0;
  }

  .title {
    font-weight: 500;
    color: var(--text);
  }

  .message {
    padding: var(--space-3) var(--space-4);
    border-radius: var(--radius-card);
    background: var(--primary-container);
    color: var(--on-primary-container);
    white-space: pre-line;
  }

  .error {
    color: var(--error);
  }
</style>
