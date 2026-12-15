import { showFailure, type SnackbarService } from '../../../lib/components/snackbar.svelte.js';
import { t } from '../../../lib/i18n/index.svelte';
import { testSequence, type ActivitiesHttp } from '../../../lib/services/activities';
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
      const executed = await testSequence(this.http, steps);
      this.snackbar.show(t('activity_editor.test_done', { count: executed }));
    } catch (error) {
      showFailure(this.snackbar, t('activity_editor.test_failed', { reason: errorMessage(error) }));
    } finally {
      this.running = false;
    }
  }
}
