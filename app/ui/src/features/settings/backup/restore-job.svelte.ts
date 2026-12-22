import {
  backupTarget,
  compareRestored,
  exportBackup,
  importBackup,
  type BackupTarget,
  type RestoreComparison,
} from '../../../lib/services/backup';
import { HubError, type HubHttpClient } from '../../../lib/services/http';
import type { RestoredSecrets } from '../../../lib/services/types';
import { errorMessage } from '../../../lib/util/errors';

type RestoreHttp = Pick<HubHttpClient, 'get' | 'post' | 'baseUrl'>;

export type RestorePhase =
  | { readonly phase: 'idle' }
  | { readonly phase: 'restoring' }
  | { readonly phase: 'checking' }
  /** The restore ended every session: the comparison runs once signed in again. */
  | { readonly phase: 'sign-in' }
  /** The Hub refused the restore before it wrote anything. */
  | { readonly phase: 'refused'; readonly message: string }
  /**
   * Restored. `comparison` is null when the Hub's files could not be read back (`checkError`);
   * `signInOn` when the restored accounts turned sign-in on.
   */
  | {
      readonly phase: 'done';
      readonly comparison: RestoreComparison | null;
      readonly checkError: string;
      readonly signInOn: boolean;
      readonly warning: string;
      readonly secrets: RestoredSecrets | null;
    }
  /** The restore failed in a way that may have written part of it: the comparison says what. */
  | {
      readonly phase: 'failed';
      readonly message: string;
      readonly comparison: RestoreComparison | null;
    };

interface RestoreRequest {
  readonly hub: string;
  readonly target: BackupTarget;
  readonly payload: unknown;
  readonly restoreNetwork: boolean;
}

type Outcome =
  | {
      readonly ok: true;
      readonly signInOn: boolean;
      readonly warning: string;
      readonly secrets: RestoredSecrets | null;
    }
  | { readonly ok: false; readonly message: string };

/**
 * One restore and the check of what the Hub stored after it (docs/UI_DESIGN.md 10.2, Long
 * operations). It outlives the screen: the user may leave and come back, and a restore that ends
 * every session (a full backup, the accounts) is checked once the user signed in again.
 */
export class RestoreJob {
  phase = $state.raw<RestorePhase>({ phase: 'idle' });
  private request: RestoreRequest | null = null;
  private outcome: Outcome | null = null;

  get busy(): boolean {
    return this.phase.phase === 'restoring' || this.phase.phase === 'checking';
  }

  async restore(
    http: RestoreHttp,
    target: BackupTarget,
    payload: unknown,
    restoreNetwork: boolean,
  ): Promise<void> {
    this.request = { hub: http.baseUrl, target, payload, restoreNetwork };
    this.phase = { phase: 'restoring' };
    try {
      const reply = await importBackup(http, target, payload, restoreNetwork);
      this.outcome = {
        ok: true,
        signInOn: reply.auth_enabled === true,
        warning: reply.warning ?? '',
        secrets: reply.secrets ?? null,
      };
    } catch (error) {
      const message = errorMessage(error);
      // A refused section (400, 413), a busy Hub (409) or a refused account (401, 403): nothing was
      // written. A write failure (500) or no answer may have left part of it in place.
      if (error instanceof HubError && (error.kind === 'unauthorized' || isRefusal(error.status))) {
        this.phase = { phase: 'refused', message };
        return;
      }
      this.outcome = { ok: false, message };
    }
    await this.check(http);
  }

  /** Reads back what the Hub stores and compares it with what was sent. */
  async check(http: RestoreHttp): Promise<void> {
    const { request, outcome } = this;
    if (!request || !outcome) return;
    // Another Hub was chosen meanwhile: its files say nothing about this restore.
    if (request.hub !== http.baseUrl) {
      this.reset();
      return;
    }
    this.phase = { phase: 'checking' };
    let comparison: RestoreComparison | null = null;
    let checkError = '';
    try {
      // With the passwords: a file that holds them is compared with what the Hub stored of them.
      const stored = await exportBackup(
        http,
        request.target,
        backupTarget(request.target).secrets === 'optional',
      );
      comparison = compareRestored(request.target, request.payload, stored, request.restoreNetwork);
    } catch (error) {
      if (error instanceof HubError && error.kind === 'unauthorized') {
        this.phase = { phase: 'sign-in' };
        return;
      }
      checkError = errorMessage(error);
    }
    this.phase = outcome.ok
      ? {
          phase: 'done',
          comparison,
          checkError,
          signInOn: outcome.signInOn,
          warning: outcome.warning,
          secrets: outcome.secrets,
        }
      : { phase: 'failed', message: outcome.message, comparison };
  }

  reset(): void {
    this.request = null;
    this.outcome = null;
    this.phase = { phase: 'idle' };
  }
}

function isRefusal(status: number | null): boolean {
  return status === 400 || status === 403 || status === 409 || status === 413;
}

let appJob: RestoreJob | undefined;

/** The app's restore job, created on first use. */
export function appRestoreJob(): RestoreJob {
  appJob ??= new RestoreJob();
  return appJob;
}
