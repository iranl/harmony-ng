<script lang="ts">
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { InstalledPlugin } from '../../../lib/services/types';
  import PluginConfigFields from '../PluginConfigFields.svelte';
  import { configFields, configValues, typedConfig, type ConfigValue } from '../plugin-config';

  /**
   * The settings of one plugin of the device (docs/UI_INVENTORY.md 7.2.14), as the plugin
   * declares them. `config` is what the Hub stores; keys the plugin does not declare (a token its
   * pairing saved) are kept.
   */
  interface Props {
    pluginId: string;
    /** Undefined while the plugins are read, or when the plugin is not installed. */
    plugin: InstalledPlugin | undefined;
    config: Readonly<Record<string, unknown>>;
    onchange: (config: Record<string, unknown>) => void;
  }

  let { pluginId, plugin, config, onchange }: Props = $props();

  const fields = $derived(configFields(plugin));

  // What was typed, as long as the stored config is the one it gave: a save trims text, which
  // would otherwise move the caret while typing. A config read again shows as stored.
  let typed = $state.raw<{ from: string; values: Record<string, ConfigValue> } | null>(null);
  const values = $derived(
    typed && typed.from === JSON.stringify(config)
      ? typed.values
      : plugin
        ? typedConfig(plugin, config)
        : {},
  );

  function change(key: string, value: ConfigValue): void {
    if (!plugin) return;
    const next = { ...values, [key]: value };
    const stored = { ...config, ...configValues(plugin, next) };
    typed = { from: JSON.stringify(stored), values: next };
    onchange(stored);
  }
</script>

<section>
  <SectionLabel
    label={t('device_settings.plugin_settings', {
      name: plugin?.device_definition?.display_name || plugin?.name || pluginId,
    })}
  />
  {#if fields.length > 0}
    <div class="fields">
      <PluginConfigFields {fields} {values} onchange={change} />
    </div>
  {:else}
    <p class="help">
      {t(plugin ? 'device_settings.plugin_no_fields' : 'device_settings.plugin_missing')}
    </p>
  {/if}
</section>

<style>
  .fields {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .help {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.5;
  }
</style>
