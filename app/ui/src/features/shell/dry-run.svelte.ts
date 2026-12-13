import type { HubHttpClient } from '../../lib/services/http';
import { getHubSettings, saveHubSettings } from '../../lib/services/hubSettings';
import type { HubSettings } from '../../lib/services/types';

export type DryRunHttp = Pick<HubHttpClient, 'get' | 'post'>;

/**
 * The Hub's dry run (docs/API.md 1.9): while it is on, nothing goes out over infrared, Bluetooth
 * or MQTT. It is the state of the running daemon, read from the Hub settings.
 */
export class DryRunState {
  active = $state(false);
  /** The last Turn off did not reach the Hub, or the Hub kept the dry run on. */
  failed = $state(false);
  private reads = 0;
  private turningOff = false;

  constructor(private readonly http: DryRunHttp) {}

  /** Reads `GET /api/settings`. Out of reach: the state stays as it is (the banner says so). */
  async read(): Promise<void> {
    const read = (this.reads += 1);
    let settings: HubSettings;
    try {
      settings = await getHubSettings(this.http);
    } catch {
      return;
    }
    // A read or a Turn off started since: this answer is older.
    if (read !== this.reads) return;
    this.active = settings.dry_run;
    if (!this.active) this.failed = false;
  }

  /** `POST /api/settings` with `dry_run: false`; resolves true once the Hub sends for real. */
  async turnOff(): Promise<boolean> {
    if (this.turningOff) return false;
    this.turningOff = true;
    // A read under way was asked before the change: its answer must not bring the banner back.
    this.reads += 1;
    try {
      const settings = await saveHubSettings(this.http, { dry_run: false });
      this.active = settings.dry_run;
    } catch {
      // Unchanged as far as the app knows.
    } finally {
      this.turningOff = false;
    }
    this.failed = this.active;
    return !this.active;
  }
}
