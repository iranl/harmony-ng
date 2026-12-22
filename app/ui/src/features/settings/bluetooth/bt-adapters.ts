import {
  BT_ROLES,
  type BtAdapterConfig,
  type BtAdaptersConfig,
  type BtAdaptersInfo,
  type BtPresentAdapter,
  type BtRole,
} from '../../../lib/services/types';

/**
 * The Bluetooth adapters as the settings edit them (docs/API.md 6.10): `bt_adapters.json`, the
 * adapters the kernel has that it does not list yet, and what each adapter can do.
 */

/** The most adapters the Hub takes (bt_adapters.h). */
export const BT_ADAPTERS_MAX = 4;

/** Controllers that can take another address for a while, which `page` needs (bt_cmd.c). */
const PAGE_MANUFACTURERS = new Set([10, 15, 305, 9]);

/** An answer of `GET /api/bt/adapters` (an older Hub answers something else, or nothing). */
export function isAdaptersInfo(value: unknown): value is BtAdaptersInfo {
  const info = value as BtAdaptersInfo | null;
  return Boolean(info && Array.isArray(info.adapters) && Array.isArray(info.present) && info.roles);
}

/** The section is worth showing: more than one adapter is configured or plugged in. */
export function adaptersShown(info: BtAdaptersInfo | null): boolean {
  return Boolean(info && (info.multi || info.present.length > 1));
}

/** The editable configuration of what the Hub answered, every role named. */
export function adaptersConfig(info: BtAdaptersInfo): BtAdaptersConfig {
  const adapters = info.adapters.map(({ id, addr, hci, label }) => ({
    id,
    ...(addr && { addr }),
    ...(hci && { hci }),
    ...(label && { label }),
  }));
  const roles = Object.fromEntries(
    BT_ROLES.map((role) => [role, info.roles[role] ?? 'default']),
  ) as Record<BtRole, string>;
  return { adapters, roles };
}

/** The name an adapter is shown with: its label, else its id. */
export const adapterName = (adapter: Pick<BtAdapterConfig, 'id' | 'label'>) =>
  adapter.label?.trim() || adapter.id;

/** The first free `usbN` id. */
export function nextAdapterId(config: BtAdaptersConfig): string {
  const taken = new Set(config.adapters.map((each) => each.id));
  for (let n = 1; ; n++) if (!taken.has(`usb${n}`)) return `usb${n}`;
}

/** The plugged-in adapters no configured one is (by address, else by `hciN`). */
export function unlistedAdapters(
  config: BtAdaptersConfig,
  present: readonly BtPresentAdapter[],
): BtPresentAdapter[] {
  return present.filter(
    (each) =>
      !config.adapters.some((adapter) =>
        adapter.addr
          ? adapter.addr.toUpperCase() === each.addr.toUpperCase()
          : adapter.hci === each.hci,
      ),
  );
}

/** Adds a plugged-in adapter, found again by its address however the kernel numbers it. */
export function addAdapter(config: BtAdaptersConfig, found: BtPresentAdapter): BtAdaptersConfig {
  if (config.adapters.length >= BT_ADAPTERS_MAX) return config;
  return {
    ...config,
    adapters: [...config.adapters, { id: nextAdapterId(config), addr: found.addr.toUpperCase() }],
  };
}

/** Removes an adapter other than `default`; its jobs go back to `default`. */
export function removeAdapter(config: BtAdaptersConfig, id: string): BtAdaptersConfig {
  if (id === 'default') return config;
  const roles = Object.fromEntries(
    BT_ROLES.map((role) => [role, config.roles[role] === id ? 'default' : config.roles[role]]),
  ) as Record<BtRole, string>;
  return { adapters: config.adapters.filter((each) => each.id !== id), roles };
}

export function setLabel(config: BtAdaptersConfig, id: string, label: string): BtAdaptersConfig {
  return {
    ...config,
    adapters: config.adapters.map((each) => {
      if (each.id !== id) return each;
      const { label: _old, ...rest } = each;
      return label.trim() ? { ...rest, label: label.trim() } : rest;
    }),
  };
}

export function setRole(config: BtAdaptersConfig, role: BtRole, id: string): BtAdaptersConfig {
  return { ...config, roles: { ...config.roles, [role]: id } };
}

/**
 * Whether the adapter's controller can wake a console (`page`): false when its running
 * `hub_btstack` named a controller that cannot change its address, null when that is not known.
 */
export function canPage(info: BtAdaptersInfo | null, id: string): boolean | null {
  const manufacturer = info?.adapters.find((each) => each.id === id)?.manufacturer;
  if (manufacturer === undefined || manufacturer < 0) return null;
  return PAGE_MANUFACTURERS.has(manufacturer);
}

/** Two configurations store the same file. */
export function sameAdapters(a: BtAdaptersConfig, b: BtAdaptersConfig): boolean {
  return JSON.stringify(a) === JSON.stringify(b);
}

/** The adapter a device without its own goes to: the one with the `hid_host` job. */
export function defaultDeviceAdapter(info: BtAdaptersInfo): BtAdapterConfig | undefined {
  return info.adapters.find((each) => each.id === (info.roles.hid_host ?? 'default'));
}
