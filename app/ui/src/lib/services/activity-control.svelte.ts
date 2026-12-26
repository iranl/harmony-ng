/**
 * The activities and the Hub's activity state, for every screen: the list, what runs, the
 * transition under way (target, steps, the queued request) and the actions that start, power off
 * or cancel. The app shell creates one and hands it down by context, so a start from any screen
 * shows in the activity banner over every view (docs/UI_DESIGN.md 7.1 to 7.3).
 */
import { getContext, setContext, untrack } from 'svelte';
import {
  cancelActivity,
  getActivities,
  isPowerOffEntry,
  powerOff,
  POWER_OFF_ID,
  resendActivity,
  restartActivity,
  setSleepTimer,
  startActivity,
  type ActivitiesHttp,
  type HelpToggleDevice,
} from './activities';
import type { HubStore } from './hub.svelte';
import type { Activity, ActivityProgressEvent } from './types';
import { errorMessage } from '../util/errors';

export type ActivityHub = Pick<
  HubStore,
  | 'connection'
  | 'snapshot'
  | 'activityState'
  | 'activityProgress'
  | 'sleepTimer'
  | 'sleepTimerAt'
  | 'configChanged'
  | 'staleFiles'
  | 'markFresh'
> &
  // Optional: the shell's store doubles predate it.
  Partial<Pick<HubStore, 'expectTransition'>>;

/** `unknown` while the Hub is out of reach: never shown as off (docs/UI_DESIGN.md 1.4). */
export type ActivityPhase = 'unknown' | 'off' | 'starting' | 'running' | 'stopping';

/** The progress frame's `error` (docs/API.md 10.9): -5 unknown device, -6 unknown command. */
export type StepFailure = 'device' | 'command' | 'send';

export interface TransitionStep {
  step: number;
  total: number;
  desc: string;
  failure?: StepFailure;
}

export type FailedStep = TransitionStep & { failure: StepFailure };

/** A transition that ended with steps the Hub could not send. */
export interface TransitionFailure {
  /** Where the Hub went: an activity id, or {@link POWER_OFF_ID}. */
  target: string;
  /** The activity whose sequence holds the failed steps: the target, or the one turned off. */
  activity: string | null;
  count: number;
  steps: FailedStep[];
  /** A step ended the transition: the Hub is not in {@link target} (docs/API.md 4.3a). */
  ended?: true;
}

export type ActivityAction =
  'start' | 'power_off' | 'cancel' | 'resend' | 'restart' | 'sleep_timer';

/** A request the Hub refused or did not answer; the shell shows it in a snackbar. */
export interface ActivityActionError {
  action: ActivityAction;
  /** The activity a start was for. */
  activity?: string;
  message: string;
}

const TRANSITION_COMPLETED = 'Transition completed';
const TRANSITION_FAILED = 'Transition failed';

function stepFailure(code: number | undefined): StepFailure | undefined {
  if (code === undefined || code === 0) return undefined;
  if (code === -5) return 'device';
  if (code === -6) return 'command';
  return 'send';
}

export class ActivityControl {
  /** The activities to start, in display order; null until the Hub answered. */
  activities = $state<Activity[] | null>(null);
  /** The steps of the transition under way, or of the last one. */
  steps = $state<TransitionStep[]>([]);
  failure = $state<TransitionFailure | null>(null);
  /** Why the last read of the list failed; null once a read succeeds. */
  loadError = $state<string | null>(null);
  /** The last failed request, until the activity banner reports it. */
  error = $state<ActivityActionError | null>(null);

  /**
   * What this app asked for, shown until the Hub ends it: `sent`, then `answered` by the route,
   * `seen` once the Hub's state shows the transition. The Hub may send its `starting` before or
   * after the route's answer.
   */
  private request = $state<{ target: string; stage: 'sent' | 'answered' | 'seen' } | null>(null);
  /** The target of {@link steps}, and whether its transition has ended. */
  private stepsTarget = $state<string | null>(null);
  private stepsClosed = $state(true);
  /** The activity that ran when the current list of steps began. */
  private from: string | null = null;
  private reads = 0;
  private readonly activitiesStale = $derived.by(() => this.hub.staleFiles.includes('activities'));

  phase = $derived.by((): ActivityPhase => {
    const state = this.hub.activityState;
    if (this.hub.connection !== 'connected' || state === null) return 'unknown';
    // A newer firmware may send a state this app does not know.
    return (['off', 'starting', 'running', 'stopping'] as const)[state.state] ?? 'unknown';
  });

  /** The running activity's id; during a start, still the activity before it. */
  currentId = $derived.by(() =>
    this.phase === 'unknown' ? null : (this.hub.activityState?.activity ?? null),
  );

  /** The running activity, once the list has it. */
  running = $derived(this.phase === 'running' ? (this.activityById(this.currentId) ?? null) : null);

  transitioning = $derived(
    this.phase === 'starting' ||
      this.phase === 'stopping' ||
      (this.phase !== 'unknown' && this.request !== null),
  );

  /** Where the transition goes; null when the Hub has not said yet. */
  target = $derived.by((): string | null => {
    if (!this.transitioning) return null;
    if (!this.stepsClosed) return this.stepsTarget;
    return this.request?.target ?? (this.phase === 'stopping' ? POWER_OFF_ID : null);
  });

  /** The request the Hub holds until the transition ends ("Next"). */
  queued = $derived.by(() =>
    this.phase === 'unknown' ? null : (this.hub.activityState?.queued ?? null),
  );

  sleepTimerSupported = $derived.by(
    () => this.hub.snapshot?.hub.capabilities.includes('sleep_timer') ?? false,
  );

  constructor(
    readonly hub: ActivityHub,
    private readonly http: ActivitiesHttp,
  ) {}

  /** Follows the Hub store; returns the cleanup. Call once from the app shell. */
  start(): () => void {
    return $effect.root(() => {
      // Another Hub, or a store that never connected: its activities are not known.
      $effect(() => {
        if (this.hub.snapshot === null) untrack(() => this.forget());
      });

      $effect(() => {
        if (this.hub.connection !== 'connected') return;
        // The first read; a stale list (a Hub switch, a restart) is read by the next effect.
        if (this.activities === null && !this.activitiesStale) untrack(() => void this.load());
      });

      $effect(() => {
        if (this.activitiesStale && this.hub.connection === 'connected')
          untrack(() => void this.load());
      });

      $effect(() => {
        if (this.hub.configChanged?.files.includes('activities')) untrack(() => void this.load());
      });

      $effect(() => {
        const progress = this.hub.activityProgress;
        if (progress) untrack(() => this.follow(progress));
      });

      // A settled state once the Hub took the request ends it, also without a last progress
      // frame (a cancel, frames missed while the socket was down). Before the route's answer, a
      // settled state is the one from before the request.
      // Reading `activityState` tracks each event, not only a change of state: a switch whose
      // `starting` was missed goes from running to running and still ends the request.
      $effect(() => {
        const state = this.hub.activityState?.state;
        untrack(() => {
          const request = this.request;
          if (request === null || state === undefined) return;
          if (state === 1 || state === 3) request.stage = 'seen';
          else if (request.stage !== 'sent') this.request = null;
        });
      });
    });
  }

  activityById(id: string | null): Activity | undefined {
    return id === null ? undefined : this.activities?.find((activity) => activity.id === id);
  }

  /** Reads `GET /api/activities`; on a failure the list stays as it was. */
  async load(): Promise<void> {
    const read = (this.reads += 1);
    const stale = this.activitiesStale;
    try {
      const response = await getActivities(this.http);
      // A read started since, or another Hub: this answer is older.
      if (read !== this.reads) return;
      this.activities = response.activities.filter((activity) => !isPowerOffEntry(activity));
      this.loadError = null;
      if (stale) this.hub.markFresh(['activities']);
    } catch (error) {
      if (read === this.reads) this.loadError = errorMessage(error);
    }
  }

  /** Starts an activity, or queues it behind the transition under way. */
  startActivity(id: string): Promise<void> {
    return this.requestTransition('start', id, () => startActivity(this.http, id));
  }

  /** Turns everything off at once, without a confirmation, as the remote's Off key does. */
  powerOff(): Promise<void> {
    return this.requestTransition('power_off', POWER_OFF_ID, () => powerOff(this.http));
  }

  async cancel(): Promise<void> {
    try {
      await cancelActivity(this.http);
      this.request = null;
    } catch (error) {
      this.error = { action: 'cancel', message: errorMessage(error) };
    }
  }

  /**
   * Sends the failed activity's start sequence again (admin only). Resolves with the devices the
   * Hub left out because their power key is a toggle, or null when it refused.
   */
  async resend(): Promise<HelpToggleDevice[] | null> {
    const activity = this.failure?.target;
    if (!activity || activity === POWER_OFF_ID) return null;
    try {
      const answer = await resendActivity(this.http, activity);
      this.failure = null;
      return answer.toggleDevices;
    } catch (error) {
      this.error = { action: 'resend', activity, message: errorMessage(error) };
      return null;
    }
  }

  /**
   * Runs the running activity's start sequence again, without its stop (docs/API.md 4.3b). Not
   * a switch: the Hub's state goes starting and back to running. Resolves false when it refused.
   */
  async restart(id: string): Promise<boolean> {
    try {
      await restartActivity(this.http, id);
      // Without a socket, nothing else would tell the app the steps began.
      this.hub.expectTransition?.();
      return true;
    } catch (error) {
      this.error = { action: 'restart', activity: id, message: errorMessage(error) };
      return false;
    }
  }

  dismissFailure(): void {
    this.failure = null;
  }

  /** 1 to 240 minutes, 0 cancels; the `sleep_timer` event brings the new state. */
  async setSleepTimer(minutes: number): Promise<void> {
    if (this.phase !== 'running' || this.currentId === null) return;
    try {
      await setSleepTimer(this.http, minutes, this.currentId);
    } catch (error) {
      this.error = { action: 'sleep_timer', message: errorMessage(error) };
    }
  }

  private async requestTransition(
    action: 'start' | 'power_off',
    target: string,
    call: () => Promise<{ state: string }>,
  ): Promise<void> {
    // Behind a running transition the Hub queues it: its state then shows it as "Next".
    if (this.phase !== 'starting' && this.phase !== 'stopping')
      this.request = { target, stage: 'sent' };
    try {
      const answer = await call();
      // Without a socket, nothing else would tell the app the transition began.
      if (answer.state !== 'queued') this.hub.expectTransition?.();
      const request = this.request;
      if (request?.target !== target) return;
      if (answer.state === 'queued') this.request = null;
      else if (request.stage === 'sent') request.stage = 'answered';
    } catch (error) {
      if (this.request?.target === target) this.request = null;
      this.error = {
        action,
        activity: action === 'start' ? target : undefined,
        message: errorMessage(error),
      };
    }
  }

  /** One `activity_progress` frame: a step of the transition, or its end. */
  private follow(progress: ActivityProgressEvent): void {
    // The steps after the Switched marker: the activity runs, or another list of steps does.
    if (progress.tail) return;
    const ended = progress.desc === TRANSITION_FAILED;
    if (ended || progress.desc === TRANSITION_COMPLETED) {
      const count = progress.failedSteps ?? 0;
      // A failed transition's last frame names the activity the Hub stayed in.
      const target = ended ? (this.stepsTarget ?? progress.activityId) : progress.activityId;
      this.stepsClosed = true;
      this.request = null;
      this.failure =
        count > 0
          ? {
              target,
              activity: target === POWER_OFF_ID ? this.from : target,
              count,
              steps: this.steps.filter((step): step is FailedStep => step.failure !== undefined),
              // Help that ends leaves its activity running: that is sent again, not started.
              ...(ended && target !== progress.activityId && { ended }),
            }
          : null;
      return;
    }
    // A first step after later ones starts again: a transition to the same target that was
    // cancelled or lost its last frame is over.
    const restarted = progress.currentStep === 1 && this.steps.some((known) => known.step > 1);
    if (this.stepsClosed || progress.activityId !== this.stepsTarget || restarted) {
      // A new transition: the previous one's steps and failure are over.
      this.steps = [];
      this.failure = null;
      this.stepsClosed = false;
      this.stepsTarget = progress.activityId;
      // Off is no activity: a failed power off from there has no sequence to fix.
      const from = this.hub.activityState?.activity ?? null;
      this.from = from === POWER_OFF_ID ? null : from;
    }
    const step: TransitionStep = {
      step: progress.currentStep,
      total: progress.totalSteps,
      desc: progress.stepDesc,
      failure: stepFailure(progress.error),
    };
    this.steps = [...this.steps.filter((known) => known.step !== step.step), step];
  }

  private forget(): void {
    this.reads += 1;
    this.activities = null;
    this.loadError = null;
    this.steps = [];
    this.failure = null;
    this.request = null;
    this.stepsTarget = null;
    this.stepsClosed = true;
    this.from = null;
    this.error = null;
  }
}

const CONTEXT = Symbol('activity-control');

/** Makes the activity control available to the screens below the calling component (the shell). */
export function setActivityControl(control: ActivityControl): void {
  setContext(CONTEXT, control);
}

/** The app's activity control, from a screen or any component under the shell. */
export function getActivityControl(): ActivityControl {
  const control = getContext<ActivityControl | undefined>(CONTEXT);
  if (control === undefined) throw new Error('getActivityControl() needs the app shell above it.');
  return control;
}
