<script lang="ts">
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { callPluginSetup } from '../../../lib/services/plugins';
  import type {
    InstalledPlugin,
    PluginSetupAction,
    PluginSetupField,
    PluginSetupSchema,
  } from '../../../lib/services/types';
  import { isRecord } from '../../../lib/util/guards';
  import { errorMessage } from '../../../lib/util/errors';
  import { addDeviceHref } from './device-wizard';

  interface Props {
    http: HubHttpClient;
    plugin: InstalledPlugin;
    schema: PluginSetupSchema;
  }

  let { http, plugin, schema }: Props = $props();

  function initialValues(s: PluginSetupSchema): Record<string, string | boolean> {
    const out: Record<string, string | boolean> = {};
    for (const section of s.sections) {
      for (const field of section.fields ?? []) {
        if (!field?.key) continue;
        if (field.type === 'boolean') {
          out[field.key] = field.default === true;
        } else {
          out[field.key] = field.default === undefined ? '' : String(field.default);
        }
      }
    }
    return out;
  }

  let values = $state<Record<string, string | boolean>>({});
  let busyAction = $state<string | null>(null);
  let statusMessage = $state('');
  let statusTone = $state<'info' | 'warning' | 'error'>('info');
  let suggestedConfig = $state<Record<string, unknown> | null>(null);
  let initializedFor = $state<PluginSetupSchema | null>(null);

  function applyReturnedValues(raw: unknown): void {
    if (!isRecord(raw)) return;
    const next = { ...values };
    for (const [k, v] of Object.entries(raw)) {
      if (typeof v === 'boolean' || typeof v === 'string' || typeof v === 'number') {
        next[k] = typeof v === 'boolean' ? v : String(v);
      }
    }
    values = next;
  }

  function filterDeviceConfig(raw: unknown): Record<string, unknown> | null {
    if (!isRecord(raw)) return null;
    const declared = new Set(
      (plugin.device_definition?.config_fields ?? []).map((f) => f.key).filter(Boolean),
    );
    if (declared.size === 0) return null;
    const filtered: Record<string, unknown> = {};
    for (const [k, v] of Object.entries(raw)) {
      if (
        declared.has(k) &&
        (typeof v === 'string' || typeof v === 'number' || typeof v === 'boolean')
      ) {
        filtered[k] = v;
      }
    }
    return Object.keys(filtered).length > 0 ? filtered : null;
  }

  function serializedParams(): Record<string, unknown> {
    const out: Record<string, unknown> = {};
    for (const section of schema.sections) {
      for (const field of section.fields ?? []) {
        if (!field?.key) continue;
        const v = values[field.key];
        if (field.type === 'number') {
          out[field.key] = Number(v || 0);
        } else {
          out[field.key] = v;
        }
      }
    }
    return out;
  }

  async function runAction(actionId: string): Promise<void> {
    busyAction = actionId;
    statusMessage = '';
    try {
      const reply = await callPluginSetup(http, plugin.id, actionId, serializedParams());
      if (reply.ok) {
        statusTone = 'info';
        const data = isRecord(reply.data) ? reply.data : null;
        if (data?.values) applyReturnedValues(data.values);
        const filtered = data?.device_config ? filterDeviceConfig(data.device_config) : null;
        if (filtered) suggestedConfig = filtered;
        if (typeof data?.message === 'string' && data.message) {
          statusMessage = data.message;
        } else if (reply.reason) {
          statusMessage = reply.reason;
        }
      } else {
        statusTone = 'error';
        statusMessage = reply.reason || t('plugins.setup_action_failed');
      }
    } catch (error) {
      statusTone = 'error';
      statusMessage = errorMessage(error);
    } finally {
      busyAction = null;
    }
  }

  $effect(() => {
    if (initializedFor === schema) return;
    initializedFor = schema;
    values = initialValues(schema);
    if (schema.init_action && plugin.running) {
      void runAction(schema.init_action);
    }
  });

  function fieldText(field: PluginSetupField): string {
    const v = values[field.key];
    return typeof v === 'string' ? v : '';
  }

  function setFieldText(field: PluginSetupField, next: string): void {
    values = { ...values, [field.key]: next };
  }

  function actionVariant(action: PluginSetupAction): 'filled' | 'tonal' {
    return action.primary ? 'filled' : 'tonal';
  }
</script>

<div class="setup-schema">
  {#if schema.description}<p class="intro">{schema.description}</p>{/if}

  {#if statusMessage}
    <Banner tone={statusTone} message={statusMessage} />
  {/if}

  {#if suggestedConfig}
    <Banner tone="info" message={t('plugins.setup_device_ready')} />
    <a class="wizard-link" href={addDeviceHref(plugin.id)}>{t('plugins.add_device')}</a>
  {/if}

  {#each schema.sections as section, idx (section.title ?? idx)}
    <section class="section">
      {#if section.title}<SectionLabel label={section.title} />{/if}
      {#if section.description}<p class="caption">{section.description}</p>{/if}

      <div class="fields">
        {#each section.fields ?? [] as field (field.key)}
          {#if field.type === 'boolean'}
            <SwitchRow
              label={field.label}
              description={field.description}
              checked={values[field.key] === true}
              disabled={busyAction !== null}
              onchange={(on) => (values = { ...values, [field.key]: on })}
            />
          {:else if field.type === 'select'}
            <label class="select-field">
              <span class="select-label">{field.label}</span>
              <select
                value={fieldText(field)}
                disabled={busyAction !== null}
                onchange={(e) => setFieldText(field, (e.currentTarget as HTMLSelectElement).value)}
              >
                {#each field.options ?? [] as opt (opt.value)}
                  <option value={opt.value}>{opt.label}</option>
                {/each}
              </select>
              {#if field.description}<span class="caption">{field.description}</span>{/if}
            </label>
          {:else if field.type === 'password'}
            <TextField
              label={field.label}
              value={fieldText(field)}
              placeholder={field.placeholder ?? ''}
              type="password"
              showPasswordLabel={t('actions.show_password')}
              hidePasswordLabel={t('actions.hide_password')}
              hint={field.description}
              disabled={busyAction !== null}
              oninput={(e) => setFieldText(field, (e.currentTarget as HTMLInputElement).value)}
            />
          {:else}
            <TextField
              label={field.label}
              value={fieldText(field)}
              placeholder={field.placeholder ?? ''}
              type={field.type === 'number' ? 'number' : 'text'}
              hint={field.description}
              disabled={busyAction !== null}
              oninput={(e) => setFieldText(field, (e.currentTarget as HTMLInputElement).value)}
            />
          {/if}
        {/each}
      </div>

      {#if (section.actions ?? []).length > 0}
        <div class="actions">
          {#each section.actions ?? [] as action (action.id)}
            <Button
              variant={actionVariant(action)}
              disabled={busyAction !== null || !plugin.running}
              onclick={() => void runAction(action.id)}
            >
              {action.label}
            </Button>
          {/each}
        </div>
      {/if}
    </section>
  {/each}
</div>

<style>
  .setup-schema {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .intro,
  .caption {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .section {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .fields {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .select-field {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
  }

  .select-label {
    font-size: var(--size-label);
    color: var(--text);
  }

  .select-field select {
    min-height: var(--touch-min);
    padding: 0 var(--space-3);
    border-radius: var(--radius-control);
    border: 1px solid var(--border);
    background: var(--surface);
    color: var(--text);
    font-size: var(--size-body);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .wizard-link {
    margin-inline-start: var(--space-2);
    color: var(--primary);
    font-weight: 500;
  }
</style>
