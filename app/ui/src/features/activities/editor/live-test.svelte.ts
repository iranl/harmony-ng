import { SvelteSet } from 'svelte/reactivity';
import {
  appSnackbar,
  showFailure,
  type SnackbarService,
} from '../../../lib/components/snackbar.svelte.js';
import { t } from '../../../lib/i18n/index.svelte';
import {
  testSequence,
  testSequenceTimeoutMs,
  type ActivitiesHttp,
} from '../../../lib/services/activities';
import { appHubHttp, appHubs } from '../../../lib/services/app-hub';
import { hubUnreachable } from '../../../lib/services/http';
import type { ActivityStep } from '../../../lib/services/types';
import { errorMessage } from '../../../lib/util/errors';

/**
 * Test Live of the editor's sequences (docs/UI_INVENTORY.md 6.13): sends the steps being edited
 * to the devices, unsaved. One test at a time on a Hub, whichever sequence it is: two at once
 * would mix their keys on its devices. The answer comes in a snackbar, also once the editor is
 * left, unless the user is on another Hub by then.
 */
export class LiveTest {
  /** The Hubs a test runs on. */
  private readonly busy = new SvelteSet<string>();
  /** The Hubs whose test got no answer, until it would be over. */
  private readonly unanswered = new SvelteSet<string>();

  constructor(
    private readonly http: ActivitiesHttp,
    private readonly snackbar: Pick<SnackbarService, 'show'>,
    /** The Hub the client talks to now; a test stays on the Hub it went to. */
    private readonly hub: () => string = () => '',
  ) {}

  /** Whether a test runs on the Hub in use. */
  get running(): boolean {
    return this.busy.has(this.hub());
  }

  /** Whether the test on the Hub in use got no answer, and its time is not over yet. */
  get waiting(): boolean {
    return this.unanswered.has(this.hub());
  }

  async run(steps: readonly ActivityStep[]): Promise<void> {
    const hub = this.hub();
    if (this.busy.has(hub) || steps.length === 0) return;
    this.busy.add(hub);
    const started = Date.now();
    try {
      await testSequence(this.http, steps);
      if (this.hub() === hub) this.snackbar.show(t('activity_editor.test_done'));
    } catch (error) {
      // Without an answer the client cannot tell whether the steps arrived; once they did, the
      // Hub sends them all, even after the request gave up or the connection dropped.
      const unanswered = hubUnreachable(error);
      if (this.hub() === hub) {
        showFailure(
          this.snackbar,
          unanswered
            ? t('activity_editor.test_unanswered')
            : t('activity_editor.test_failed', { reason: errorMessage(error) }),
        );
      }
      // No second test on that Hub until this one would be over: their keys would mix.
      if (unanswered) {
        this.unanswered.add(hub);
        await sleep(testSequenceTimeoutMs(steps) - (Date.now() - started));
      }
    } finally {
      this.unanswered.delete(hub);
      this.busy.delete(hub);
    }
  }
}

function sleep(ms: number): Promise<void> {
  return new Promise((done) => setTimeout(done, Math.max(0, ms)));
}

let instance: LiveTest | undefined;

/** The app's Test Live, one for every editor screen: leaving one does not end its test. */
export function appLiveTest(): LiveTest {
  instance ??= new LiveTest(appHubHttp, appSnackbar(), () => appHubs().baseUrl);
  return instance;
}
