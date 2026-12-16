import {
  appSnackbar,
  showFailure,
  type SnackbarService,
} from '../../../lib/components/snackbar.svelte.js';
import { t } from '../../../lib/i18n/index.svelte';
import { testSequence, type ActivitiesHttp } from '../../../lib/services/activities';
import { appHubHttp } from '../../../lib/services/app-hub';
import { HubError } from '../../../lib/services/http';
import type { ActivityStep } from '../../../lib/services/types';
import { errorMessage } from '../../../lib/util/errors';

/**
 * Test Live of the editor's sequences (docs/UI_INVENTORY.md 6.13): sends the steps being edited
 * to the devices, unsaved. One test at a time, whichever sequence it is: two at once would mix
 * their keys on the devices. The answer comes in a snackbar, also once the editor is left.
 */
export class LiveTest {
  running = $state(false);

  constructor(
    private readonly http: ActivitiesHttp,
    private readonly snackbar: Pick<SnackbarService, 'show'>,
  ) {}

  async run(steps: readonly ActivityStep[]): Promise<void> {
    if (this.running || steps.length === 0) return;
    this.running = true;
    try {
      await testSequence(this.http, steps);
      this.snackbar.show(t('activity_editor.test_done'));
    } catch (error) {
      // The Hub goes on sending when the request gives up: the test may well be running.
      const timedOut = error instanceof HubError && error.kind === 'timeout';
      showFailure(
        this.snackbar,
        timedOut
          ? t('activity_editor.test_timeout')
          : t('activity_editor.test_failed', { reason: errorMessage(error) }),
      );
    } finally {
      this.running = false;
    }
  }
}

let instance: LiveTest | undefined;

/** The app's Test Live, one for every editor screen: leaving one does not end its test. */
export function appLiveTest(): LiveTest {
  instance ??= new LiveTest(appHubHttp, appSnackbar());
  return instance;
}
