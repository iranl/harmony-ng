import { t } from '../../lib/i18n/index.svelte';
import { appHubHttp, appSession } from '../../lib/services/app-hub';
import { getHub } from '../../lib/services/hub.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import { getMarketplace, getPlugins, installFromMarketplace } from '../../lib/services/plugins';
import { getRfStatus, startRemoteUpdate } from '../../lib/services/rf';
import { followOta, NO_OTA_TRACK, otaView, type OtaTrack } from '../../lib/services/rf-status';
import type { SessionStore } from '../../lib/services/session.svelte';
import { appStorage, type KeyValueStorage } from '../../lib/services/storage';
import type { InstalledPlugin, MarketplacePlugin, RfStatus } from '../../lib/services/types';
import { plainVersion } from '../../lib/services/update';
import { errorMessage } from '../../lib/util/errors';
import { appHubUpdate, type HubUpdate } from './hub-update.svelte';
import {
  hubItem,
  hubPending,
  pluginItems,
  remoteItems,
  runOrder,
  type RemoteItem,
  type UpdateItem,
} from './updates-plan';

/** How an item's update ended; `at` is when the app saw it end. */
export type ItemResult =
  { kind: 'done'; version: string; at: number } | { kind: 'failed'; message: string };

/** A finished item stays listed with its result once the offer is gone. */
export interface FinishedItem {
  item: UpdateItem;
  result: ItemResult;
}

/** The steps under way: one item, or "Update all". */
export interface UpdateRun {
  keys: string[];
  index: number;
  /** "Stop after this step" was asked. */
  stopping: boolean;
}

/** The run kept over the reload that follows the Hub's update (docs/UI_DESIGN.md 10.2). */
const RUN_KEY = 'updates.run';
/** A kept run older than this is not carried on. */
const RESUME_LIMIT_MS = 60 * 60_000;
/** A remote that has not started its update by then will not. */
const REMOTE_START_LIMIT_MS = 60_000;
/** A remote that has not come back with its new version by then needs looking at. */
const REMOTE_LIMIT_MS = 15 * 60_000;

/** Reloads the app on the Updates screen, where the kept run carries on. */
function reloadOnUpdates(): void {
  window.location.hash = '#/settings/updates';
  window.location.reload();
}

interface KeptRun {
  at: number;
  finished: Record<string, FinishedItem>;
}

/** The Hub's reason a remote did not take the update, as the user's next step. */
function remoteFailure(error: string): string {
  if (/wake remote|ACK OTA_START/i.test(error)) return t('updates.remote_asleep');
  if (/low battery/i.test(error)) return t('updates.remote_battery');
  return t('rf.ota_failed', { error });
}

/**
 * Every update in one place (docs/UI_DESIGN.md 7.6, Updates): the Hub, the remotes' RF updates
 * and the plugins, in that order. One item at a time, or "Update all", which stops at the first
 * failure and, once the Hub has restarted, reloads the app and carries on with the rest.
 */
export class Updates {
  installed = $state.raw<InstalledPlugin[] | null>(null);
  /** Read when the screen opens: the Hub downloads it from the internet (docs/UI_DESIGN.md 16). */
  catalog = $state.raw<MarketplacePlugin[] | null>(null);
  catalogError = $state('');
  finished = $state.raw<Record<string, FinishedItem>>({});
  run = $state.raw<UpdateRun | null>(null);
  /** The RF status read while a remote updates; the event stream's otherwise. */
  private polled = $state.raw<RfStatus | null>(null);

  // Functions, not values: the services the constructor takes are set after these fields.
  readonly rf = $derived.by(() => this.polled ?? this.hub.rfStatus);
  readonly hubEntry = $derived.by(() => hubItem(this.update.status));
  readonly hubPending = $derived.by(() => hubPending(this.update.offer));
  // While the Hub waits for its update, the remotes will receive its new version.
  readonly remotes = $derived.by(() =>
    remoteItems(
      this.rf,
      this.hubPending && this.hubEntry
        ? this.hubEntry.available
        : plainVersion(this.update.status?.current_version),
      this.hubPending,
    ),
  );
  readonly plugins = $derived.by(() =>
    this.installed && this.catalog
      ? pluginItems(this.installed, this.catalog, this.hubPending, this.session.status !== 'open')
      : null,
  );
  readonly items: UpdateItem[] = $derived([
    ...(this.hubEntry ? [this.hubEntry] : []),
    ...this.remotes,
    ...(this.plugins ?? []),
  ]);
  /** What the Settings row counts: the plugins once their catalog was read. */
  readonly count = $derived(this.items.filter((item) => item.state.kind !== 'skipped').length);
  readonly steps = $derived(runOrder(this.items));
  /** The rows of each group: the offers, then the finished items whose offer is gone. */
  readonly groups = $derived.by(() => {
    const keys = this.items.map((item) => item.key);
    const rows = [
      ...this.items,
      ...Object.values(this.finished)
        .map(({ item }) => item)
        .filter((item) => !keys.includes(item.key)),
    ];
    return {
      hub: rows.filter((item) => item.kind === 'hub'),
      remote: rows.filter((item) => item.kind === 'remote'),
      plugin: rows.filter((item) => item.kind === 'plugin'),
    };
  });

  constructor(
    private readonly http: Pick<HubHttpClient, 'get' | 'post'>,
    private readonly update: HubUpdate,
    /** The RF status of the event stream. */
    private readonly hub: { readonly rfStatus: RfStatus | null },
    private readonly session: Pick<SessionStore, 'status'>,
    private readonly storage: KeyValueStorage,
    private readonly options: {
      now?: () => number;
      wait?: (ms: number) => Promise<void>;
      reload?: () => void;
      pollMs?: number;
    } = {},
  ) {}

  private now(): number {
    return (this.options.now ?? Date.now)();
  }

  /** Reads the installed plugins and the catalog; a part that fails says so and stays empty. */
  async load(refresh = false): Promise<void> {
    const plugins = getPlugins(this.http).then(
      (reply) => (this.installed = reply.plugins),
      () => undefined,
    );
    this.catalogError = '';
    const catalog = getMarketplace(this.http, refresh).then(
      (entries) => (this.catalog = entries),
      (error: unknown) => (this.catalogError = errorMessage(error)),
    );
    await Promise.all([plugins, catalog]);
  }

  /** Carries on with a run kept over the reload after the Hub's update, once the state is read. */
  async resume(): Promise<void> {
    const raw = this.storage.get(RUN_KEY);
    if (!raw) return;
    this.storage.remove(RUN_KEY);
    let kept: KeptRun;
    try {
      kept = JSON.parse(raw) as KeptRun;
    } catch {
      return;
    }
    if (this.now() - kept.at > RESUME_LIMIT_MS) return;
    this.finished = { ...kept.finished, ...this.finished };
    // The Hub still offers an update: running it again is the user's choice, not a resume.
    if (!this.hubPending) await this.updateAll();
  }

  /**
   * Every ready item in order. The items that wait for the Hub follow its update: the app reloads
   * once the Hub runs its new version, then {@link resume} carries on. `token`: for a private
   * update source, sent with the Hub's update.
   */
  updateAll(token = ''): Promise<void> {
    const waiting = this.items.some((item) => item.state.kind === 'locked');
    return this.execute(this.steps, token, waiting);
  }

  updateOne(item: UpdateItem): Promise<void> {
    return this.execute([item], '', false);
  }

  stopAfterStep(): void {
    if (this.run) this.run = { ...this.run, stopping: true };
  }

  /** The item's result, or its place in the run under way. */
  progress(key: string): 'running' | 'waiting' | ItemResult | null {
    const run = this.run;
    const index = run?.keys.indexOf(key) ?? -1;
    if (run && index === run.index) return 'running';
    if (run && index > run.index && !run.stopping) return 'waiting';
    return this.finished[key]?.result ?? null;
  }

  /** `carryOn`: more steps come after the Hub's, by a reload when they wait for it. */
  private async execute(
    steps: readonly UpdateItem[],
    token: string,
    carryOn: boolean,
  ): Promise<void> {
    if (this.run || steps.length === 0) return;
    this.run = { keys: steps.map((step) => step.key), index: 0, stopping: false };
    try {
      for (const [index, item] of steps.entries()) {
        this.run = { ...this.run, index };
        const result = await this.step(item, carryOn || index < steps.length - 1, token);
        if (!result) return; // The app reloads.
        this.finished = { ...this.finished, [item.key]: { item, result } };
        if (result.kind === 'failed' || this.run.stopping) return;
      }
    } finally {
      this.run = null;
    }
  }

  /** One update; null when the app reloads to carry on after the Hub's restart. */
  private async step(item: UpdateItem, more: boolean, token: string): Promise<ItemResult | null> {
    switch (item.kind) {
      case 'hub': {
        const result = await this.update.install(token);
        if (result.kind === 'done' && more) {
          // The Hub serves a new app with its new version: load it, then carry on.
          const finished = { ...this.finished, hub: { item, result } };
          this.storage.set(RUN_KEY, JSON.stringify({ at: this.now(), finished }));
          (this.options.reload ?? reloadOnUpdates)();
          return null;
        }
        return result;
      }
      case 'remote':
        return this.updateRemote(item);
      case 'plugin':
        try {
          await installFromMarketplace(this.http, item.entry);
          await this.load();
          return { kind: 'done', version: item.available, at: this.now() };
        } catch (error) {
          return {
            kind: 'failed',
            message: t('plugins.install_failed', { error: errorMessage(error) }),
          };
        }
    }
  }

  /** Starts a remote's RF update and follows the status to its end (see {@link followOta}). */
  private async updateRemote(item: RemoteItem): Promise<ItemResult> {
    const slot = item.slot.slot;
    try {
      await startRemoteUpdate(this.http, slot);
    } catch (error) {
      return { kind: 'failed', message: remoteFailure(errorMessage(error)) };
    }
    const wait = this.options.wait ?? ((ms) => new Promise((done) => setTimeout(done, ms)));
    const started = this.now();
    let track: OtaTrack = NO_OTA_TRACK;
    try {
      for (;;) {
        await wait(this.options.pollMs ?? 2000);
        let status: RfStatus;
        try {
          status = await getRfStatus(this.http);
        } catch {
          continue; // A missed read: the next one tells.
        }
        this.polled = status;
        const ota = otaView(status);
        if (ota.phase === 'failed' && ota.slot === slot) {
          return { kind: 'failed', message: remoteFailure(ota.error) };
        }
        // Done once the remote reports its new version: it is no longer offered the update, even
        // when no read caught the transfer. A stop needs the transfer seen (see followOta).
        const remote = status.slots.find((each) => each.slot === slot);
        if (ota.phase === 'idle' && remote && remote.ota_available !== true) {
          return { kind: 'done', version: remote.sw_version ?? '', at: this.now() };
        }
        track = followOta(track, status, this.now());
        if (track.outcome?.kind === 'stopped') {
          return { kind: 'failed', message: t('updates.remote_stopped') };
        }
        const elapsed = this.now() - started;
        if (!track.slot && elapsed > REMOTE_START_LIMIT_MS) {
          return { kind: 'failed', message: t('updates.remote_asleep') };
        }
        if (elapsed > REMOTE_LIMIT_MS) return { kind: 'failed', message: t('updates.remote_lost') };
      }
    } finally {
      this.polled = null;
    }
  }
}

let instance: Updates | null = null;

/**
 * The app's updates, created on first use: a run carries on when its screen is left. Its derived
 * values belong to a root of their own, not to the screen that first asked: they stay live once
 * that screen is gone.
 */
export function appUpdates(): Updates {
  if (!instance) {
    $effect.root(() => {
      instance = new Updates(appHubHttp, appHubUpdate(), getHub(), appSession(), appStorage());
    });
  }
  return instance!;
}
