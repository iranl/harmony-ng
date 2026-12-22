import { errorMessage } from '../../../lib/util/errors';

/**
 * The request a creator runs (a test, a save): whether it is under way, what it said, and why it
 * failed. One at a time; {@link reset} forgets it, and the answer of a request made before is
 * dropped, so a creator moved to another device or transport never shows the last one's.
 */
export class CreatorRequest {
  busy = $state(false);
  /** What the last request said once done, for the status line. */
  done = $state('');
  error = $state('');
  private round = 0;

  reset(): void {
    this.round += 1;
    this.busy = false;
    this.done = this.error = '';
  }

  /** Runs `work`, whose answer is the status line; resolves to whether it went through. */
  async run(work: () => Promise<string>): Promise<boolean> {
    this.reset();
    const mine = this.round;
    this.busy = true;
    try {
      const said = await work();
      if (mine === this.round) this.done = said;
      return mine === this.round;
    } catch (failure) {
      if (mine === this.round) this.error = errorMessage(failure);
      return false;
    } finally {
      if (mine === this.round) this.busy = false;
    }
  }
}
