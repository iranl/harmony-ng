import type { InstalledPlugin, PluginConfigField } from '../../lib/services/types';

/** A plugin setting as typed: text, or on and off for a boolean field. */
export type ConfigValue = string | boolean;

/** A field's kind, read without regard to case as plugins write it ("boolean", "Number"). */
export const fieldType = (field: PluginConfigField) => field.type?.toLowerCase() ?? '';

/** Whether the field is an on and off switch. */
export const isBooleanField = (field: PluginConfigField) => fieldType(field) === 'boolean';

/** A stored value that turns a boolean field on, as the Hub reads it: true, non-zero, "true", "1". */
export function flagOn(value: unknown): boolean {
  if (typeof value === 'number') return value !== 0;
  if (typeof value === 'string') return value.toLowerCase() === 'true' || value === '1';
  return value === true;
}

/** The plugin's device settings (docs/PLUGINS.md, `config_fields`), those with a key. */
export function configFields(plugin: InstalledPlugin | undefined): PluginConfigField[] {
  return (plugin?.device_definition?.config_fields ?? []).filter((field) => field?.key);
}

/** A device's stored settings as the form shows them: each field's value, else its default. */
export function typedConfig(
  plugin: InstalledPlugin,
  stored: Readonly<Record<string, unknown>>,
): Record<string, ConfigValue> {
  return Object.fromEntries(
    configFields(plugin).map((field) => {
      const value = stored[field.key] ?? field.default;
      return [field.key, isBooleanField(field) ? flagOn(value) : String(value ?? '')];
    }),
  );
}

/** A plugin's settings as the form opens them: each field's default. */
export function defaultConfig(plugin: InstalledPlugin): Record<string, ConfigValue> {
  return typedConfig(plugin, {});
}

/**
 * The settings saved: on and off for a boolean field, a number for a number field, text trimmed
 * but a password, the default for a field left empty (android-app/src/app/app_devices_studio.js,
 * `submitNewDeviceProfile`).
 */
export function configValues(
  plugin: InstalledPlugin,
  typed: Readonly<Record<string, ConfigValue>> = {},
): Record<string, unknown> {
  return Object.fromEntries(
    configFields(plugin).map((field) => {
      const value = typed[field.key];
      if (isBooleanField(field))
        return [field.key, value === undefined ? flagOn(field.default) : value === true];
      // A password keeps its spaces, as a template's setup does (`setupValues`).
      const text =
        typeof value !== 'string' ? '' : fieldType(field) === 'password' ? value : value.trim();
      if (fieldType(field) === 'number') return [field.key, Number(text || field.default || 0)];
      return [field.key, text !== '' ? text : (field.default ?? '')];
    }),
  );
}
