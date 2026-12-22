import { Mirror } from './mirror';
import { isRecord } from '../util/guards';
import { mqttButtonTopic, type NewDevice } from './devices';
import { pluginDefaultCommands } from './plugins';
import type { DeviceCommand, PluginDeviceDefinition } from './types';

/**
 * Curated device templates (harmony-ng-plugins `devices/`, format in its README.md), as the legacy
 * UI reads them (android-app/src/device_templates.js): the index and the templates come from
 * GitHub through jsDelivr, else raw.githubusercontent, only once the user opens the list. Template
 * text is untrusted: the screens show it as text, and the Hub checks the device it becomes.
 */
export const TEMPLATE_SOURCES = [
  'https://cdn.jsdelivr.net/gh/Harmony-NG/harmony-ng-plugins@main/',
  'https://raw.githubusercontent.com/Harmony-NG/harmony-ng-plugins/main/',
] as const;

/** The transports a template may offer, as a Combined device names them (docs/API.md 3.10). */
export const TEMPLATE_TRANSPORTS = ['ir', 'bt', 'http', 'tcp', 'mqtt', 'plugin'] as const;
export type TemplateTransportKey = (typeof TEMPLATE_TRANSPORTS)[number];

/** An entry of `devices/index.json`. */
export interface TemplateEntry {
  id: string;
  name: string;
  file: string;
  manufacturer?: string;
  model?: string;
  description?: string;
  transports?: string[];
  /** The plugin the template's plugin transport needs. */
  plugin?: string;
}

interface TransportBlock {
  label?: string;
  default?: boolean;
  /** The `http` or `tcp` connection, with `{{key}}` placeholders. */
  connection?: Record<string, unknown>;
  /** The plugin transport's plugin, its config and whether its default commands come too. */
  id?: string;
  config?: Record<string, unknown>;
  default_commands?: boolean;
  /** The Bluetooth host's advertised identity: vendor_id, product_id (docs/API.md 3.2) and name. */
  settings?: Record<string, unknown>;
}

/** One setup field of a template. */
export interface TemplateField {
  key: string;
  label?: string;
  type?: string;
  required?: boolean;
  default?: string | number;
  placeholder?: string;
  min?: number;
  max?: number;
}

/** A template file (schema 1). */
export interface DeviceTemplate {
  schema: 1;
  name?: string;
  manufacturer?: string;
  model?: string;
  icon?: string;
  transports: Partial<Record<string, TransportBlock>>;
  setup?: { message?: string; fields?: unknown[] };
  commands: unknown[];
}

/** A transport a template offers, in the template's order (its priority). */
export interface TemplateTransport {
  key: TemplateTransportKey;
  label: string;
  /** Ticked when the setup opens. */
  default: boolean;
  plugin: string;
}

/** The setup values typed in: text, or a whole number (NaN when the text was not one). */
export type SetupValues = Record<string, string | number>;

const PLACEHOLDER = /\{\{([a-zA-Z0-9_]+)\}\}/g;

/** The `{{key}}` placeholders of the template's transports and commands. */
export function templatePlaceholders(template: DeviceTemplate): string[] {
  const keys = new Set<string>();
  const walk = (value: unknown): void => {
    if (typeof value === 'string')
      for (const match of value.matchAll(PLACEHOLDER)) keys.add(match[1]);
    else if (Array.isArray(value)) value.forEach(walk);
    else if (isRecord(value)) Object.values(value).forEach(walk);
  };
  walk(template.transports);
  walk(template.commands);
  return [...keys];
}

/** The template's setup fields: objects with a safe key, each key once (a template is untrusted). */
export function setupFields(template: DeviceTemplate): TemplateField[] {
  const seen = new Set<string>();
  const fields = Array.isArray(template.setup?.fields) ? template.setup.fields : [];
  return fields.filter((field): field is TemplateField => {
    if (!isRecord(field) || typeof field.key !== 'string') return false;
    if (!/^[a-zA-Z0-9_]+$/.test(field.key) || seen.has(field.key)) return false;
    seen.add(field.key);
    return true;
  });
}

/**
 * Checks a template file: schema 1, with transports and commands, and a setup field for every
 * placeholder (one without would be posted empty: an empty host the Hub saves).
 */
export function readTemplate(data: unknown): DeviceTemplate {
  if (
    !isRecord(data) ||
    data.schema !== 1 ||
    !isRecord(data.transports) ||
    !Array.isArray(data.commands)
  ) {
    throw new Error('not a device template (schema 1)');
  }
  const template = data as unknown as DeviceTemplate;
  const fields = new Set(setupFields(template).map((field) => field.key));
  const loose = templatePlaceholders(template).find((key) => !fields.has(key));
  if (loose !== undefined)
    throw new Error(`not a device template: {{${loose}}} has no setup field`);
  return template;
}

/** The index's entries that name a template file of the repository's `devices/` folder. */
export function readTemplateIndex(data: unknown): TemplateEntry[] {
  const list = isRecord(data) && Array.isArray(data.templates) ? data.templates : [];
  return list.filter(
    (entry): entry is TemplateEntry =>
      isRecord(entry) &&
      typeof entry.id === 'string' &&
      typeof entry.name === 'string' &&
      typeof entry.file === 'string' &&
      /^devices\/[a-z0-9-]+\.json$/.test(entry.file),
  );
}

/** The templates of the repository, each file downloaded once per catalog (`Mirror`). */
export class TemplateCatalog {
  private readonly mirror: Mirror;

  constructor(download?: typeof fetch) {
    this.mirror = new Mirror(TEMPLATE_SOURCES, download);
  }

  async index(): Promise<TemplateEntry[]> {
    return readTemplateIndex(await this.mirror.json('devices/index.json'));
  }

  async template(entry: Pick<TemplateEntry, 'file'>): Promise<DeviceTemplate> {
    return readTemplate(await this.mirror.json(entry.file));
  }
}

let appCatalog: TemplateCatalog | null = null;

/** The app's template catalog, created on first use: what it downloaded serves every wizard. */
export function appTemplates(): TemplateCatalog {
  appCatalog ??= new TemplateCatalog();
  return appCatalog;
}

/** The template's transports in its order, each with its label, default and plugin. */
export function templateTransports(template: DeviceTemplate): TemplateTransport[] {
  return Object.keys(template.transports)
    .filter((key): key is TemplateTransportKey =>
      (TEMPLATE_TRANSPORTS as readonly string[]).includes(key),
    )
    .map((key) => {
      const block = template.transports[key] ?? {};
      return {
        key,
        label: typeof block.label === 'string' ? block.label : '',
        default: block.default === true,
        plugin: key === 'plugin' && typeof block.id === 'string' ? block.id : '',
      };
    });
}

/**
 * `{{key}}` replaced with the setup value; a string that is only `{{key}}` takes the value as it
 * is (a number stays a number). Only the values' own keys: `{{constructor}}` is no value.
 */
export function fillPlaceholders(value: unknown, values: SetupValues): unknown {
  const get = (key: string) => (Object.hasOwn(values, key) ? values[key] : '');
  if (typeof value === 'string') {
    const whole = /^\{\{([a-zA-Z0-9_]+)\}\}$/.exec(value);
    if (whole) return get(whole[1]);
    return value.replace(PLACEHOLDER, (_, key: string) => String(get(key)));
  }
  if (Array.isArray(value)) return value.map((item) => fillPlaceholders(item, values));
  if (isRecord(value)) {
    return Object.fromEntries(
      Object.entries(value).map(([key, item]) => [key, fillPlaceholders(item, values)]),
    );
  }
  return value;
}

/**
 * The host of an address as typed: a URL gives its host name ("http://user:pw@10.0.0.5:8080/x"
 * is 10.0.0.5, "http://[fe80::1]/" is fe80::1); without a scheme a path, "user@" and a ":port"
 * are dropped, "[fe80::1]:8080" is fe80::1, and a bare IPv6 address (two colons or more) stays.
 */
export function hostFromTyped(typed: string): string {
  let host = typed;
  const scheme = /^[a-z][a-z0-9+.-]*:\/\//i;
  if (scheme.test(host)) {
    try {
      host = new URL(host).hostname;
    } catch {
      host = host.replace(scheme, '');
    }
  }
  host = host.replace(/[/?#].*$/, '');
  host = host.slice(host.lastIndexOf('@') + 1);
  const bracketed = /^\[([^\]]*)\](?::\d*)?$/.exec(host);
  if (bracketed) return bracketed[1];
  if ((host.match(/:/g) ?? []).length === 1) host = host.replace(/:\d*$/, '');
  return host;
}

/** A number field's range: the template's min and max, else 1 to 65535 for the key `port`. */
function numberRange(field: TemplateField): { min: number; max: number } {
  const port = field.key.toLowerCase() === 'port';
  return {
    min: typeof field.min === 'number' ? field.min : port ? 1 : -Infinity,
    max: typeof field.max === 'number' ? field.max : port ? 65535 : Infinity,
  };
}

/**
 * The setup values as typed, by field type: trimmed except a password (spaces may be part of
 * it), empty taking the default. A number field takes only a whole number (else NaN, which
 * {@link badSetupFields} reports); a host field keeps only the host ({@link hostFromTyped}).
 */
export function setupValues(
  template: DeviceTemplate,
  typed: Readonly<Record<string, string>>,
): SetupValues {
  const values: SetupValues = {};
  for (const field of setupFields(template)) {
    const trim = (text: string) => (field.type === 'password' ? text : text.trim());
    let value = trim(Object.hasOwn(typed, field.key) ? typed[field.key] : '');
    if (value === '' && field.default !== undefined) value = trim(String(field.default));
    if (field.type === 'number') {
      values[field.key] = value === '' ? '' : /^-?\d+$/.test(value) ? Number(value) : NaN;
    } else {
      values[field.key] =
        (field.type === 'host' || field.key === 'host') && value ? hostFromTyped(value) : value;
    }
  }
  return values;
}

/** The required setup fields left empty. */
export function missingSetupFields(template: DeviceTemplate, values: SetupValues): TemplateField[] {
  return setupFields(template).filter(
    (field) => field.required === true && (values[field.key] ?? '') === '',
  );
}

/** The number fields whose value is not a whole number in the field's range. */
export function badSetupFields(template: DeviceTemplate, values: SetupValues): TemplateField[] {
  return setupFields(template).filter((field) => {
    const value = values[field.key];
    if (field.type !== 'number' || value === '' || value === undefined) return false;
    const { min, max } = numberRange(field);
    return typeof value !== 'number' || !Number.isInteger(value) || value < min || value > max;
  });
}

/** `name`, or "name 2", "name 3"… when a device has it already (case ignored). */
export function uniqueDeviceName(name: string, taken: readonly string[]): string {
  const used = new Set(taken.map((existing) => existing.toLowerCase()));
  if (!used.has(name.toLowerCase())) return name;
  for (let index = 2; ; index += 1) {
    const candidate = `${name} ${index}`;
    if (!used.has(candidate.toLowerCase())) return candidate;
  }
}

const text = (value: unknown): string => (typeof value === 'string' ? value : '');

/** A template's Bluetooth vendor or product id as the Hub stores it (0 to 0xFFFF): a number, a
 * "0x000D" hex string or decimal digits. Undefined when the template's value cannot be used. */
function btSettingId(value: unknown): number | undefined {
  if (typeof value === 'number') {
    return Number.isInteger(value) && value >= 0 && value <= 0xffff ? value : undefined;
  }
  if (typeof value !== 'string') return undefined;
  const trimmed = value.trim();
  const hex = /^0x([0-9a-f]{1,4})$/i.exec(trimmed);
  if (hex) return parseInt(hex[1], 16);
  if (!/^[0-9]{1,5}$/.test(trimmed)) return undefined;
  const decimal = parseInt(trimmed, 10);
  return decimal <= 0xffff ? decimal : undefined;
}

/**
 * The Combined device for the ticked transports, in the template's order. Commands are taken
 * transport by transport in that order; of two with one name (case ignored: the Hub keeps one
 * command per name) the earlier transport's is kept (harmony-ng-plugins devices/README.md). The
 * plugin's default commands (`"default_commands": true`, from the installed plugin's definition)
 * stand at the plugin's place, after the template's own plugin commands.
 */
export function buildDeviceFromTemplate(
  template: DeviceTemplate,
  picked: readonly string[],
  values: SetupValues,
  name: string,
  pluginDefinition?: PluginDeviceDefinition,
): NewDevice {
  const order = templateTransports(template)
    .map(({ key }) => key)
    .filter((key) => picked.includes(key));
  const device: NewDevice = {
    name: name.trim() || text(template.name) || 'Device',
    manufacturer: text(template.manufacturer) || 'Generic',
    model: text(template.model) || 'Generic',
    icon: text(template.icon) || 'generic',
    type: 'Combined',
    transports: order,
  };
  for (const key of ['http', 'tcp'] as const) {
    if (order.includes(key)) {
      device[key] = fillPlaceholders(template.transports[key]?.connection ?? {}, values) as Record<
        string,
        unknown
      >;
    }
  }
  const plugin = template.transports.plugin ?? {};
  const pluginId = text(plugin.id);
  if (order.includes('plugin')) {
    device.plugin = pluginId;
    device.config = fillPlaceholders(plugin.config ?? {}, values) as Record<string, unknown>;
  }
  if (order.includes('mqtt')) {
    device.mqttTopic = mqttButtonTopic(device.name);
    device.mqttPulseMs = 1000;
  }
  if (order.includes('bt')) {
    const bt = template.transports.bt ?? {};
    if (isRecord(bt.settings)) {
      const settings = fillPlaceholders(bt.settings, values) as Record<string, unknown>;
      const vendorId = btSettingId(settings.vendor_id);
      if (vendorId !== undefined) device.btVendorId = vendorId;
      const productId = btSettingId(settings.product_id);
      if (productId !== undefined) device.btProductId = productId;
      const name = text(settings.name).trim();
      if (name) device.btName = name;
    }
  }
  const names = new Set<string>();
  const commands: DeviceCommand[] = [];
  const add = (command: DeviceCommand, transport: string) => {
    const key = command.name.toLowerCase();
    if (names.has(key)) return;
    names.add(key);
    const filled = fillPlaceholders({ ...command, transport }, values) as DeviceCommand;
    if (filled.keyCode && !filled.raw) filled.raw = filled.keyCode;
    commands.push(filled);
  };
  for (const transport of order) {
    for (const command of template.commands) {
      if (isRecord(command) && command.transport === transport && text(command.name)) {
        add(command as DeviceCommand, transport);
      }
    }
    if (transport === 'plugin' && plugin.default_commands === true) {
      for (const command of pluginDefaultCommands(pluginId, pluginDefinition)) {
        add(command, command.transport ?? 'plugin');
      }
    }
  }
  device.commands = commands;
  return device;
}
