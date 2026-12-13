import {
  appSnackbar,
  SNACKBAR_ACTION_DURATION,
  type SnackbarService,
} from '../../lib/components/snackbar.svelte.js';
import { t } from '../../lib/i18n/index.svelte';
import { appHubHttp } from '../../lib/services/app-hub';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import { appStorage, type KeyValueStorage } from '../../lib/services/storage';
import type { HubUpdateStatus, UpdateCheckResult } from '../../lib/services/types';
import {
  applyUpdate,
  checkForUpdate,
  getUpdateStatus,
  isDismissible,
  plainVersion,
  setUpdateChannel,
  updateOffer,
  type ChannelRequest,
} from '../../lib/services/update';
import { isRecord } from '../../lib/util/guards';

/** The update offer the user hid, per version: a newer one shows again. */
const DISMISSED_KEY = 'update.dismissed';
/** The Hub's own limit for a running update (docs/API.md 2.1). */
const INSTALL_LIMIT_MS = 30 * 60_000;
/** A restart that has not ended by then will not end by itself. */
const RESTART_LIMIT_MS = 5 * 60_000;
/** A Hub from before `update_state` reports `idle` at once when its update did not start. */
const IDLE_LIMIT_MS = 60_000;

interface Follow {
  /** The version that ran before the update. */
  from: string;
  startedAt: number;
  /** When the restart began: `restarting`, or the Hub out of reach. */
  restartedAt: number | null;
  /** When the Hub said idle without a restart or a new version. */
  idleSince: number | null;
  /** The last {@link HubUpdate.tick}: the time since then is held while the sign-in waits. */
  tickedAt: number;
}

/** The Hub's own refusal (docs/API.md 2.3) as the user's words, else its message. */
function installError(error: unknown): string {
  if (error instanceof HubError && isRecord(error.data)) {
    if (error.data.status === 'activity_switch') return t('update.error_switch');
    if (error.data.status === 'auth_required') return t('update.error_auth');
  }
  return t('update.install_failed', { error: error instanceof Error ? error.message : '' });
}

function isBusy(error: unknown): boolean {
  return (
    error instanceof HubError &&
    error.status === 409 &&
    isRecord(error.data) &&
    error.data.status === 'busy'
  );
}

/**
 * The Hub's software update as the whole app sees it: what the Hub offers (the banner and the Hub
 * page), the install the user confirms, and the follow of a running update to its end (the
 * blocking overlay): download and install, the services restart, the reconnection, then the
 * version the Hub runs. An update started elsewhere, or before the page loaded, is followed too.
 * The overlay feeds it the Hub's state (`read`, `connectionLost`, `tick`).
 */
export class HubUpdate {
  status = $state.raw<HubUpdateStatus | null>(null);
  dismissed = $state('');
  /** Set while the app follows an update to its end. */
  following = $state(false);
  /** The services restart: `restarting` was seen, or the Hub went out of reach. */
  restarted = $state(false);
  /** The last line of the update's output while it installs, untranslated. */
  step = $state('');
  /** The install waiting for the user's confirmation, with its token. */
  pendingInstall = $state<{ token: string } | null>(null);

  readonly offer = $derived(updateOffer(this.status));
  /** The offer the banner shows: none for a version the user hid. */
  readonly bannerOffer = $derived(
    this.offer && !(isDismissible(this.offer) && this.offer.version === this.dismissed)
      ? this.offer
      : null,
  );

  private follow: Follow | null = null;
  private reads = 0;

  constructor(
    private readonly http: Pick<HubHttpClient, 'get' | 'post'>,
    private readonly storage: KeyValueStorage,
    private readonly snackbar: Pick<SnackbarService, 'show'> = appSnackbar(),
    private readonly now: () => number = Date.now,
  ) {
    this.dismissed = storage.get(DISMISSED_KEY) ?? '';
  }

  /** Reads `GET /api/update-status`. Out of reach: nothing changes, the follow waits. */
  async read(): Promise<void> {
    const read = (this.reads += 1);
    let status: HubUpdateStatus;
    try {
      status = await getUpdateStatus(this.http);
    } catch {
      return;
    }
    // A later read is under way: this answer is older.
    if (read !== this.reads) return;
    this.status = status;
    this.advance(status);
  }

  /** Asks the Hub to check its update source, then reads what it found. */
  async check(token = ''): Promise<UpdateCheckResult> {
    const result = await checkForUpdate(this.http, token);
    await this.read();
    return result;
  }

  /** Changes the update channel (docs/API.md 2.2); the Hub clears its last check. */
  async setChannel(request: ChannelRequest): Promise<void> {
    await setUpdateChannel(this.http, request);
    await this.read();
  }

  /** Asks the user to confirm the install; the app's update layer shows the question. */
  askInstall(token = ''): void {
    this.pendingInstall = { token };
  }

  cancelInstall(): void {
    this.pendingInstall = null;
  }

  /** The confirmed install: starts it and follows it, or says why the Hub refused it. */
  async confirmInstall(): Promise<void> {
    const pending = this.pendingInstall;
    this.pendingInstall = null;
    if (!pending) return;
    const from = plainVersion(this.status?.current_version);
    try {
      await applyUpdate(this.http, pending.token);
    } catch (error) {
      // Started elsewhere meanwhile (another tab): follow that one.
      if (!isBusy(error)) {
        this.snackbar.show(installError(error), { duration: SNACKBAR_ACTION_DURATION });
        return;
      }
    }
    this.startFollow(from);
  }

  /** Hides the offer the banner shows until a newer version comes. */
  dismiss(): void {
    const offer = this.bannerOffer;
    if (!offer || !isDismissible(offer)) return;
    this.dismissed = offer.version;
    this.storage.set(DISMISSED_KEY, offer.version);
  }

  /** The Hub went out of reach during the follow: its services restart. */
  connectionLost(): void {
    if (!this.follow) return;
    this.follow.restartedAt ??= this.now();
    this.restarted = true;
  }

  /**
   * Called every few seconds during the follow: ends one the Hub never finishes. `signInPending`:
   * the Hub answers but asks to sign in, so it is up; the limits wait for the sign-in.
   */
  tick(signInPending = false): void {
    const follow = this.follow;
    if (!follow) return;
    const now = this.now();
    const held = now - follow.tickedAt;
    follow.tickedAt = now;
    if (signInPending) {
      follow.startedAt += held;
      if (follow.restartedAt !== null) follow.restartedAt += held;
      if (follow.idleSince !== null) follow.idleSince += held;
      return;
    }
    if (
      follow.restartedAt === null
        ? now - follow.startedAt > INSTALL_LIMIT_MS
        : now - follow.restartedAt > RESTART_LIMIT_MS
    ) {
      this.finish(t('update.timed_out'));
    } else if (follow.idleSince !== null && now - follow.idleSince > IDLE_LIMIT_MS) {
      this.finish(t('update.no_restart'));
    }
  }

  private startFollow(from: string): Follow {
    const now = this.now();
    this.follow = { from, startedAt: now, restartedAt: null, idleSince: null, tickedAt: now };
    this.following = true;
    this.restarted = false;
    this.step = '';
    return this.follow;
  }

  private advance(status: HubUpdateStatus): void {
    let follow = this.follow;
    if (!follow) {
      // Started elsewhere or before the page loaded: this answer already says how far it is.
      if (!status.updating) return;
      follow = this.startFollow(plainVersion(status.current_version));
    }
    // A Hub from before `update_state` only says whether it updates.
    const state = status.update_state ?? (status.updating ? 'running' : 'idle');
    const current = plainVersion(status.current_version);
    switch (state) {
      case 'running':
        // A connection lost during the download was a blip: the old daemon still answers.
        follow.restartedAt = null;
        follow.idleSince = null;
        this.restarted = false;
        this.step = (status.update_step ?? '').replace(/^\[.\]\s*/, '');
        return;
      case 'restarting':
        follow.restartedAt ??= this.now();
        this.restarted = true;
        return;
      case 'failed':
        this.finish(t('update.failed', { error: status.update_error ?? '' }));
        return;
      default:
        // Another version than before (the way back from a development build is a lower one).
        // Without the version from before, only a restart tells that the update ended.
        if (current && current !== follow.from && (follow.from || this.restarted)) {
          this.finish(t('update.done', { version: current }), {
            label: t('update.reload'),
            onclick: () => window.location.reload(),
          });
        } else if (this.restarted) {
          this.finish(t('update.unchanged', { version: current }));
        } else {
          follow.idleSince ??= this.now();
        }
    }
  }

  private finish(message: string, action?: { label: string; onclick: () => void }): void {
    this.follow = null;
    this.following = false;
    this.restarted = false;
    this.step = '';
    this.snackbar.show(message, { action, duration: SNACKBAR_ACTION_DURATION });
  }
}

let instance: HubUpdate | null = null;

/** The app's update state on {@link appHubHttp}, created on first use. */
export function appHubUpdate(): HubUpdate {
  instance ??= new HubUpdate(appHubHttp, appStorage());
  return instance;
}
