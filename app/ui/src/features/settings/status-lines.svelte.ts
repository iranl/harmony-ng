import { pluginThemeId } from '../../lib/design/app-theme';
import { initTheme, type ThemeStore } from '../../lib/design/theme.svelte';
import { getLocale, LOCALES, type MessageKey, t } from '../../lib/i18n/index.svelte';
import { appHubHttp, appHubs } from '../../lib/services/app-hub';
import type { HubStore } from '../../lib/services/hub.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import type { HubsStore } from '../../lib/services/hubs.svelte';
import { getNetworkStatus } from '../../lib/services/network';
import { getPlugins } from '../../lib/services/plugins';
import { getHubStatus } from '../../lib/services/system';
import { isRemote } from '../../lib/services/rf-status';
import { isRolledBack } from '../../lib/services/update';
import { hasAddress } from './bluetooth/bt-model';
import type { HubStatus, NetworkStatus, PluginList, RfSlot } from '../../lib/services/types';
import type { HubUpdate } from '../update/hub-update.svelte';
import { rolledBackMessage } from '../update/offer';
import type { Updates } from '../update/updates.svelte';
import { remoteName, slotSummary } from './remotes/slot-summary';
import { formatMegabytes, formatUptime } from './system/format';

type ThemeLabel = Extract<MessageKey, `status.theme_${string}`>;

/** The parts of a status line, shown with a middle dot between them. */
const line = (...parts: (string | null | undefined | false)[]): string | undefined =>
  parts.filter(Boolean).join(' · ') || undefined;

export type StatusHub = Pick<
  HubStore,
  'connection' | 'snapshot' | 'rfStatus' | 'btStatus' | 'mqttStatus'
>;

/**
 * The status line of each Settings row (docs/UI_DESIGN.md 7.6, docs/UI_INVENTORY.md 5.08): the
 * Hub's state as the legacy dashboard showed it. The remote, Bluetooth and MQTT lines follow the
 * event stream; the network, plugins and system lines are read when the list opens.
 */
export class SettingsStatus {
  private status = $state.raw<HubStatus | null>(null);
  private network = $state.raw<NetworkStatus | null>(null);
  private plugins = $state.raw<PluginList | null>(null);

  constructor(
    private readonly hub: StatusHub,
    private readonly update: Pick<HubUpdate, 'offer' | 'following' | 'rolledBack'>,
    private readonly updates: Pick<Updates, 'count' | 'run' | 'plugins'>,
    private readonly http: Pick<HubHttpClient, 'get'> = appHubHttp,
    private readonly hubs: Pick<HubsStore, 'active'> = appHubs(),
    private readonly theme: Pick<ThemeStore, 'preference' | 'appThemes'> = initTheme(),
  ) {}

  /** The Hub answers: the reads of {@link load} would fail before. */
  get connected(): boolean {
    return this.hub.connection === 'connected';
  }

  /** Reads what the event stream does not carry; a part the Hub does not answer stays empty. */
  load(): void {
    const read = <T>(request: Promise<T>, apply: (value: T) => void): void => {
      request.then(apply, () => undefined);
    };
    read(getHubStatus(this.http), (value) => (this.status = value));
    read(getNetworkStatus(this.http), (value) => (this.network = value));
    read(getPlugins(this.http), (value) => (this.plugins = value));
  }

  readonly lines: Readonly<Record<string, string | undefined>> = $derived.by(() => ({
    hub: this.hubLine(),
    updates: this.updatesLine(),
    remotes: this.remotesLine(),
    bluetooth: this.bluetoothLine(),
    integrations: this.integrationsLine(),
    network: this.network
      ? line(
          t(this.network.mode === 'ethernet' ? 'status.ethernet' : 'status.wifi'),
          this.network.ip,
        )
      : undefined,
    plugins: this.plugins
      ? this.plugins.plugins.length
        ? t('status.plugins', { count: this.plugins.plugins.length })
        : t('status.no_plugins')
      : undefined,
    system: this.status
      ? line(
          t('status.uptime', { uptime: formatUptime(this.status.uptime_sec) }),
          t('status.free', {
            size: formatMegabytes(this.status.free_kb + this.status.cache_free_kb),
          }),
        )
      : undefined,
    hubs: this.hubs.active?.name ?? t('status.this_hub'),
    app: line(this.themeLabel(), LOCALES.find((locale) => locale.code === getLocale())?.name),
  }));

  /** A built-in theme's name, or an app theme plugin's own (its id until the Hub's list is in). */
  private themeLabel(): string {
    const id = pluginThemeId(this.theme.preference);
    if (id !== null) return this.theme.appThemes.find((theme) => theme.id === id)?.name ?? id;
    return t(`status.theme_${this.theme.preference.replaceAll('-', '_')}` as ThemeLabel);
  }

  private ram(): string | undefined {
    const kb = this.status?.mem_total_kb;
    if (!kb || !Number.isInteger(kb)) return;
    if (kb >= 24576 && kb <= 32768) return t('status.ram', { size: 32 });
    if (kb >= 57344 && kb <= 65536) return t('status.ram', { size: 64 });
  }

  private hubLine(): string | undefined {
    const hub = this.hub.snapshot?.hub;
    if (!hub) return undefined;
    const offer = this.update.offer;
    return line(
      hub.hub_name,
      hub.version,
      this.ram(),
      this.update.following
        ? t('status.updating')
        : offer &&
            !isRolledBack(offer) &&
            t(offer.kind === 'repair' ? 'status.repair' : 'status.update_available'),
    );
  }

  /** How many updates wait; the plugins count once the Updates screen has read their catalog. */
  private updatesLine(): string {
    if (this.update.following || this.updates.run) return t('status.updating');
    const count = this.updates.count;
    if (count) return t('updates.status_count', { count });
    if (this.update.rolledBack) return rolledBackMessage(this.update.rolledBack);
    return t(this.updates.plugins ? 'updates.status_current' : 'updates.status_current_hub');
  }

  /** The Harmony remotes, then the Bluetooth remote (a Homatics B25), as the legacy badges did. */
  private remotesLine(): string | undefined {
    const ble = this.bleRemote();
    const rf = this.hub.rfStatus;
    if (!rf) return ble;
    if (!rf.running) return line(t('status.rf_off'), ble);
    const remotes = rf.slots.filter(isRemote);
    // With a Bluetooth remote, no Harmony remote is no news.
    if (remotes.length === 0) return ble ?? t('status.no_remote');
    if (remotes.length > 1) return line(t('status.remotes', { count: remotes.length }), ble);
    const [remote] = remotes as [RfSlot];
    return line(slotSummary(remote, remoteName(remote)), ble);
  }

  /** The Bluetooth remote the Hub is paired with, from the event stream. */
  private bleRemote(): string | undefined {
    const remote = this.hub.btStatus?.running ? this.hub.btStatus.remote : null;
    if (remote?.connected) return t('status.ble_connected');
    return hasAddress(remote?.addr) ? t('status.ble_paired') : undefined;
  }

  /** The hosts, and the keyboard the Hub types with once one is connected. */
  private bluetoothLine(): string | undefined {
    const bt = this.hub.btStatus;
    if (!bt) return undefined;
    if (!bt.running) return t('status.bt_off');
    const connected = bt.hosts.filter((host) => host.connected).length;
    return connected
      ? line(t('status.hosts', { count: connected }), t('status.keyboard_ready'))
      : t('status.no_host');
  }

  private integrationsLine(): string | undefined {
    const mqtt = this.hub.mqttStatus;
    if (!mqtt) return undefined;
    if (!mqtt.enabled) return t('status.mqtt_off');
    return line(
      t(mqtt.connected ? 'status.mqtt_connected' : 'status.mqtt_disconnected'),
      mqtt.broker,
      mqtt.haDiscovery && t('status.home_assistant'),
    );
  }
}
