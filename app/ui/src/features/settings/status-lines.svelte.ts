import { initTheme, type ThemeStore } from '../../lib/design/theme.svelte';
import { formatNumber, getLocale, LOCALES, t } from '../../lib/i18n/index.svelte';
import { appHubHttp, appHubs } from '../../lib/services/app-hub';
import type { HubStore } from '../../lib/services/hub.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import type { HubsStore } from '../../lib/services/hubs.svelte';
import { getNetworkStatus } from '../../lib/services/network';
import { getPlugins } from '../../lib/services/plugins';
import { getHubStatus } from '../../lib/services/system';
import type { HubStatus, NetworkStatus, PluginList } from '../../lib/services/types';
import type { HubUpdate } from '../update/hub-update.svelte';
import { formatMegabytes, formatUptime } from './system/format';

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
    private readonly update: Pick<HubUpdate, 'offer' | 'following'>,
    private readonly http: Pick<HubHttpClient, 'get'> = appHubHttp,
    private readonly hubs: Pick<HubsStore, 'active'> = appHubs(),
    private readonly theme: Pick<ThemeStore, 'preference'> = initTheme(),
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
    app: line(
      t(`status.theme_${this.theme.preference}`),
      LOCALES.find((locale) => locale.code === getLocale())?.name,
    ),
  }));

  private hubLine(): string | undefined {
    const hub = this.hub.snapshot?.hub;
    if (!hub) return undefined;
    const offer = this.update.offer;
    return line(
      hub.hub_name,
      hub.version,
      this.update.following
        ? t('status.updating')
        : offer && t(offer.kind === 'repair' ? 'status.repair' : 'status.update_available'),
    );
  }

  private remotesLine(): string | undefined {
    const rf = this.hub.rfStatus;
    if (!rf) return undefined;
    if (!rf.running) return t('status.rf_off');
    const remotes = rf.slots.filter((slot) => slot.active);
    if (remotes.length === 0) return t('status.no_remote');
    if (remotes.length > 1) return t('status.remotes', { count: remotes.length });
    const [remote] = remotes;
    return line(
      remote.model_name ?? remote.model ?? remote.name,
      remote.battery && formatNumber(remote.battery.percent / 100, { style: 'percent' }),
      t(remote.in_sync === false ? 'status.sync_pending' : 'status.in_sync'),
    );
  }

  private bluetoothLine(): string | undefined {
    const bt = this.hub.btStatus;
    if (!bt) return undefined;
    if (!bt.running) return t('status.bt_off');
    const connected = bt.hosts.filter((host) => host.connected).length;
    return connected ? t('status.hosts', { count: connected }) : t('status.no_host');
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
