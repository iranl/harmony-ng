import { t } from '../../../lib/i18n/index.svelte';
import type { HubHttpClient } from '../../../lib/services/http';
import { getMarketplace, getPlugins, installFromMarketplace } from '../../../lib/services/plugins';
import type { InstalledPlugin, MarketplacePlugin } from '../../../lib/services/types';

/**
 * The device types plugins add (docs/PLUGINS.md, `device_definition`): those of the installed
 * plugins, and the ones the plugin repositories offer, read only when the user asks for them
 * since the Hub downloads that catalog from the internet (docs/UI_DESIGN.md 16).
 */
export class PluginTypes {
  /** Null until the Hub's list was read. */
  installed = $state.raw<readonly InstalledPlugin[] | null>(null);
  error = $state.raw<unknown>(null);
  /** Null until the catalog was asked for. */
  catalog = $state.raw<readonly MarketplacePlugin[] | null>(null);
  catalogError = $state.raw<unknown>(null);
  catalogLoading = $state(false);

  /** The installed plugins that add a device type. */
  readonly types = $derived((this.installed ?? []).filter((plugin) => plugin.device_definition));

  /** The catalog's device types this Hub can install and does not have. */
  readonly offers = $derived(
    (this.catalog ?? []).filter(
      (entry) =>
        entry.device_definition &&
        entry.download_url &&
        entry.compatible !== false &&
        !this.installed?.some((plugin) => plugin.id === entry.id),
    ),
  );

  constructor(private readonly http: Pick<HubHttpClient, 'get' | 'post'>) {}

  find(id: string): InstalledPlugin | undefined {
    return this.installed?.find((plugin) => plugin.id === id);
  }

  async load(): Promise<void> {
    try {
      this.installed = (await getPlugins(this.http)).plugins ?? [];
      this.error = null;
    } catch (error) {
      this.error = error;
    }
  }

  async loadCatalog(): Promise<void> {
    this.catalogLoading = true;
    try {
      this.catalog = await getMarketplace(this.http);
      this.catalogError = null;
    } catch (error) {
      this.catalogError = error;
    } finally {
      this.catalogLoading = false;
    }
  }

  /** The catalog entry that installs the plugin; the catalog is read first when it was not. */
  async offer(id: string): Promise<MarketplacePlugin | undefined> {
    if (this.catalog === null) await this.loadCatalog();
    return this.offers.find((entry) => entry.id === id);
  }

  /** Installs the entry and reads the list again: resolves with the plugin as the Hub lists it. */
  async install(entry: MarketplacePlugin): Promise<InstalledPlugin> {
    await installFromMarketplace(this.http, entry);
    await this.load();
    const plugin = this.find(entry.id);
    if (!plugin) {
      throw new Error(t('device_new.install_not_listed', { name: entry.name ?? entry.id }), {
        cause: this.error,
      });
    }
    return plugin;
  }
}
