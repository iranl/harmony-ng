import {
  appSnackbar,
  SNACKBAR_ACTION_DURATION,
  type SnackbarService,
} from '../../lib/components/snackbar.svelte.js';
import { t } from '../../lib/i18n/index.svelte';
import { appHubHttp } from '../../lib/services/app-hub';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import { appStorage, type KeyValueStorage } from '../../lib/services/storage';
import type {
  HubUpdateStatus,
  UpdateCheckResult,
  UpdateStateEvent,
} from '../../lib/services/types';
import {
  applyUpdate,
  checkForUpdate,
  getUpdateStatus,
  isDismissible,
  isRolledBack,
  plainVersion,
  setUpdateChannel,
  updateOffer,
  type ChannelRequest,
} from '../../lib/services/update';
import { errorMessage } from '../../lib/util/errors';
import { isRecord } from '../../lib/util/guards';

/** The update offer the user hid, per version: a newer one shows again. */
const DISMISSED_KEY = 'update.dismissed';
/** The version of the going back the user hid. */
const ROLLED_BACK_KEY = 'update.rolled_back_hidden';
/** The Hub's own limit for a running update (docs/API.md 2.1). */
const INSTALL_LIMIT_MS = 30 * 60_000;
/** A restart that has not ended by then will not end by itself. */
const RESTART_LIMIT_MS = 5 * 60_000;
/** A Hub from before `update_state` reports `idle` at once when its update did not start. */
const IDLE_LIMIT_MS = 60_000;
/** A last check older than this, or unknown, is done again when the app opens. */
const STALE_CHECK_MS = 24 * 60 * 60_000;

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
  /** The id of the run (docs/API.md 2.1 `update_run`); null from a Hub that gives none. */
  run: string | null;
  /** The same version installed again after an unfinished system write. */
  repair: boolean;
}

/** The Hub's own refusal (docs/API.md 2.3) as the user's words, else its message. */
function installError(error: unknown): string {
  if (error instanceof HubError && isRecord(error.data)) {
    if (error.data.status === 'activity_switch') return t('update.error_switch');
    if (error.data.status === 'auth_required') return t('update.error_auth');
  }
  return t('update.install_failed', { error: errorMessage(error) });
}

/** How the last followed update ended; `at` is when the app saw the new version. */
export type HubUpdateResult =
  { kind: 'done'; version: string; at: number } | { kind: 'failed'; message: string };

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
  private rolledBackHidden = $state('');
  /** Set while the app follows an update to its end. */
  following = $state(false);
  /** The services restart: `restarting` was seen, or the Hub went out of reach. */
  restarted = $state(false);
  /** The last line of the update's output while it installs, untranslated. */
  step = $state('');
  /** The install waiting for the user's confirmation, with its token. */
  pendingInstall = $state<{ token: string } | null>(null);
  /** How the last update the app followed ended, until the next one starts. */
  result = $state.raw<HubUpdateResult | null>(null);

  readonly offer = $derived(updateOffer(this.status));
  /** The offer the banner shows: none for a version the user hid or the Hub went back from. */
  readonly bannerOffer = $derived(
    this.offer &&
      !isRolledBack(this.offer) &&
      !(isDismissible(this.offer) && this.offer.version === this.dismissed)
      ? this.offer
      : null,
  );
  /** The update the Hub went back from by itself. */
  readonly rolledBack = $derived(this.status?.update_rolled_back ?? null);
  /** The same for the banner: until the user hides it. */
  readonly bannerRolledBack = $derived(
    this.rolledBack?.version === this.rolledBackHidden ? null : this.rolledBack,
  );

  private follow: Follow | null = null;
  /** The end of the follow under way, which {@link install} waits for. */
  private ending: Promise<HubUpdateResult> | null = null;
  private settle: ((result: HubUpdateResult) => void) | null = null;
  private reads = 0;
  private staleChecked = false;
  /** A `GET /api/update-status` answered: a pushed state alone has no `last_check` to judge. */
  private statusRead = false;

  constructor(
    private readonly http: Pick<HubHttpClient, 'get' | 'post'>,
    private readonly storage: KeyValueStorage,
    private readonly snackbar: Pick<SnackbarService, 'show'> = appSnackbar(),
    private readonly now: () => number = Date.now,
  ) {
    this.dismissed = storage.get(DISMISSED_KEY) ?? '';
    this.rolledBackHidden = storage.get(ROLLED_BACK_KEY) ?? '';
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
    this.statusRead = true;
    this.status = status;
    // An update succeeded since: the same version may fail again on a later try.
    if (!status.update_rolled_back) this.hideRolledBack('');
    this.advance(status);
  }

  /** Asks the Hub to check its update source, then reads what it found. */
  async check(token = ''): Promise<UpdateCheckResult> {
    const result = await checkForUpdate(this.http, token);
    await this.read();
    return result;
  }

  /**
   * Once after the app opens, when the state is read: asks the Hub for a check when its last one
   * is more than a day old or unknown (a Hub from before its own daily check, a Hub just started).
   * A check refused or failed leaves the banner as it was; the next app start asks again.
   */
  async checkIfStale(): Promise<void> {
    const status = this.status;
    if (this.staleChecked || !this.statusRead || !status || status.updating) return;
    this.staleChecked = true;
    const last = status.last_check;
    if (typeof last === 'number' && this.now() - last * 1000 < STALE_CHECK_MS) return;
    try {
      await this.check();
    } catch {
      // Out of reach, or not allowed (a development channel while sign-in is off)
    }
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
    if (pending) await this.start(pending.token);
  }

  /**
   * Starts the install and follows it; resolves once the follow ends, or at once when the Hub
   * refuses it. The Updates screen's "Update all" asks its own question before.
   */
  async install(token = ''): Promise<HubUpdateResult> {
    return (await this.start(token)) ?? this.ending!;
  }

  /** Starts the install and its follow; the refusal, else null once the follow runs. */
  private async start(token: string): Promise<HubUpdateResult | null> {
    const from = plainVersion(this.status?.current_version);
    const repair = this.offer?.kind === 'repair';
    let run: string | null = null;
    try {
      run = (await applyUpdate(this.http, token)).update_run ?? null;
    } catch (error) {
      // Started elsewhere meanwhile (another tab): follow that one.
      if (!isBusy(error)) {
        const message = installError(error);
        this.snackbar.show(message, { duration: SNACKBAR_ACTION_DURATION });
        return { kind: 'failed', message };
      }
    }
    this.hideRolledBack('');
    this.startFollow(from, run, repair);
    return null;
  }

  /** Hides the offer the banner shows until a newer version comes. */
  dismiss(): void {
    const offer = this.bannerOffer;
    if (!offer || !isDismissible(offer)) return;
    this.dismissed = offer.version;
    this.storage.set(DISMISSED_KEY, offer.version);
  }

  /** Hides the going back from `version` in the banner; `''`: shows the next one again. */
  hideRolledBack(version: string): void {
    if (version === this.rolledBackHidden) return;
    this.rolledBackHidden = version;
    this.storage.set(ROLLED_BACK_KEY, version);
  }

  /**
   * A pushed update state (docs/API.md 10.13d), which can show a `restarting` too short for the
   * reads. It carries no versions: an idle one waits for the read that follows it.
   */
  pushed(event: UpdateStateEvent): void {
    if (event.update_state === 'idle') return;
    // Newer than any read under way: that read's answer is dropped.
    this.reads += 1;
    const { updating, update_state, update_run, update_target, update_error } = event;
    this.status = {
      ...this.status,
      updating,
      update_state,
      update_run,
      update_target,
      update_error,
    };
    this.advance(this.status);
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
      // Only a Hub that restarted may still go back to the previous version by itself.
      this.finish(t(follow.restartedAt === null ? 'update.timed_out' : 'update.restart_timed_out'));
    } else if (follow.idleSince !== null && now - follow.idleSince > IDLE_LIMIT_MS) {
      this.finish(t('update.no_restart'));
    }
  }

  private startFollow(from: string, run: string | null = null, repair = false): Follow {
    const now = this.now();
    this.follow = {
      from,
      startedAt: now,
      restartedAt: null,
      idleSince: null,
      tickedAt: now,
      run,
      repair,
    };
    this.following = true;
    this.restarted = false;
    this.step = '';
    this.result = null;
    this.ending = new Promise((resolve) => (this.settle = resolve));
    return this.follow;
  }

  private advance(status: HubUpdateStatus): void {
    let follow = this.follow;
    if (!follow) {
      // Started elsewhere or before the page loaded: this answer already says how far it is.
      if (!status.updating) return;
      follow = this.startFollow(plainVersion(status.current_version), status.update_run ?? null);
    }
    // A follow that began with a pushed state, which has no versions: the old daemon still runs
    // while the update does, so its version is the one from before.
    if (!follow.from && status.updating) follow.from = plainVersion(status.current_version);
    // A Hub that answered the apply without an id may still name the run in its state.
    if (follow.run === null && status.updating && status.update_run) follow.run = status.update_run;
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
      default: {
        // The new daemon removes the record of the run before it answers: idle without it means
        // the services restarted, however short the restart was.
        const restarted =
          this.restarted || (follow.run !== null && status.update_run !== follow.run);
        // Another version than before (the way back from a development build is a lower one).
        // Without the version from before, only a restart tells that the update ended.
        if (current && current !== follow.from && (follow.from || restarted)) {
          this.finishDone(current);
        } else if (restarted && follow.repair) {
          // A repair installs the same version: whether the system is written now tells.
          if (status.kernel_incomplete) this.finish(t('update.repair_failed'));
          else this.finishDone(current);
        } else if (restarted) {
          this.finish(t('update.unchanged', { version: current }));
        } else {
          follow.idleSince ??= this.now();
        }
      }
    }
  }

  private finishDone(version: string): void {
    this.finish(
      t('update.done', { version }),
      { kind: 'done', version, at: this.now() },
      { label: t('update.reload'), onclick: () => window.location.reload() },
    );
  }

  private finish(
    message: string,
    result: HubUpdateResult = { kind: 'failed', message },
    action?: { label: string; onclick: () => void },
  ): void {
    this.follow = null;
    this.following = false;
    this.restarted = false;
    this.step = '';
    this.result = result;
    this.settle?.(result);
    this.settle = null;
    this.snackbar.show(message, { action, duration: SNACKBAR_ACTION_DURATION });
  }
}

let instance: HubUpdate | null = null;

/** The app's update state on {@link appHubHttp}, created on first use. */
export function appHubUpdate(): HubUpdate {
  instance ??= new HubUpdate(appHubHttp, appStorage());
  return instance;
}
