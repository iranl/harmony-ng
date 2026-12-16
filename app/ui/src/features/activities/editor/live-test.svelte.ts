import { SvelteSet } from 'svelte/reactivity';
import {
  appSnackbar,
  showFailure,
  type SnackbarService,
} from '../../../lib/components/snackbar.svelte.js';
import { t } from '../../../lib/i18n/index.svelte';
import { testSequence, type ActivitiesHttp } from '../../../lib/services/activities';
import { appHubHttp, appHubs } from '../../../lib/services/app-hub';
import { HubError } from '../../../lib/services/http';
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

  async run(steps: readonly ActivityStep[]): Promise<void> {
    const hub = this.hub();
    if (this.busy.has(hub) || steps.length === 0) return;
    this.busy.add(hub);
    try {
      await testSequence(this.http, steps);
      if (this.hub() === hub) this.snackbar.show(t('activity_editor.test_done'));
    } catch (error) {
      if (this.hub() !== hub) return;
      // The Hub goes on sending when the request gives up: the test may well be running.
      const timedOut = error instanceof HubError && error.kind === 'timeout';
      showFailure(
        this.snackbar,
        timedOut
          ? t('activity_editor.test_timeout')
          : t('activity_editor.test_failed', { reason: errorMessage(error) }),
      );
    } finally {
      this.busy.delete(hub);
    }
  }
}

let instance: LiveTest | undefined;

/** The app's Test Live, one for every editor screen: leaving one does not end its test. */
export function appLiveTest(): LiveTest {
  instance ??= new LiveTest(appHubHttp, appSnackbar(), () => appHubs().baseUrl);
  return instance;
}
