import type { MessageKey } from '../../../lib/i18n/index.svelte';
import {
  badSetupFields,
  missingSetupFields,
  setupFields,
  setupValues,
  templateTransports,
  uniqueDeviceName,
  type DeviceTemplate,
} from '../../../lib/services/device-templates';
import { deviceNameTooLong } from '../../../lib/services/devices';

/** What the user fills in to finish a template (docs/UI_INVENTORY.md 7.1.05). */
export interface TemplateSetup {
  name: string;
  /** The transports ticked. */
  transports: string[];
  /** Each setup field as typed. */
  typed: Record<string, string>;
}

/** The template's name made unique among the devices ("Sonos speaker 2"). */
export function templateDeviceName(template: DeviceTemplate, taken: readonly string[]): string {
  return uniqueDeviceName(template.name || 'Device', taken);
}

/** The setup a template opens with: its default transports and the defaults of its fields. */
export function openSetup(template: DeviceTemplate, taken: readonly string[]): TemplateSetup {
  return {
    name: templateDeviceName(template, taken),
    transports: templateTransports(template)
      .filter((transport) => transport.default)
      .map(({ key }) => key),
    typed: Object.fromEntries(
      setupFields(template).map((field) => [field.key, String(field.default ?? '')]),
    ),
  };
}

export interface SetupErrors {
  name?: MessageKey;
  transports?: MessageKey;
  /** By field key. */
  fields: Record<string, MessageKey>;
}

/**
 * What keeps the template from being created: a name too long, no transport, a required or
 * invalid field.
 */
export function setupErrors(template: DeviceTemplate, setup: TemplateSetup): SetupErrors {
  const values = setupValues(template, setup.typed);
  const fields: Record<string, MessageKey> = {};
  for (const field of missingSetupFields(template, values)) {
    fields[field.key] = 'device_new.field_required';
  }
  for (const field of badSetupFields(template, values)) {
    fields[field.key] = 'device_new.field_invalid';
  }
  return {
    ...(deviceNameTooLong(setup.name.trim()) && { name: 'device_new.name_too_long' }),
    ...(setup.transports.length === 0 && { transports: 'device_new.transports_required' }),
    fields,
  };
}

export function hasSetupErrors(errors: SetupErrors): boolean {
  return (
    errors.name !== undefined ||
    errors.transports !== undefined ||
    Object.keys(errors.fields).length > 0
  );
}
