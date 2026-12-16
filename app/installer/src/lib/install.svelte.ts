/**
 * The state of the installer window: which screen shows, the steps, the prompt waiting for an
 * answer and how the last run ended. It turns the backend's outputs into that state and the
 * user's actions into backend calls.
 */
import {
  STEP_IDS,
  type Backend,
  type CommandError,
  type FailureCode,
  type LogEvent,
  type Output,
  type PromptEvent,
  type Reply,
  type ResultError,
  type ResultEvent,
  type Setup,
  type StepEvent,
  type StepId,
  isCommandError,
} from './backend';

export type Screen = 'start' | 'run' | 'done' | 'failed';
export type StepState = 'waiting' | 'running' | 'done' | 'skipped' | 'failed';

export interface StepView {
  id: StepId;
  state: StepState;
  /** The installer's last message for the step. */
  message: string;
  /** 0 to 100 while the installer reports it. */
  percent: number | null;
}

/** Why the last run failed: a step the installer reports, or the runner itself. */
export type Failure =
  { kind: 'step'; error: ResultError } | { kind: 'runner'; code: FailureCode; detail: string };

/** A line of the debug log, stamped when it arrived. */
export interface LogEntry extends Omit<LogEvent, 'type'> {
  /** Unique within the window, for keyed lists. */
  id: number;
  /** When the line arrived, in milliseconds since the epoch. */
  time: number;
}

/** How many lines the debug log keeps, as the backend's log does. */
export const LOG_LINES = 5000;

/** The steps that write to the Hub: stopping during one asks first. */
const WRITE_STEPS: readonly StepId[] = ['deploy', 'kernel6'];

const STEP_STATES: Record<StepEvent['status'], StepState> = {
  start: 'running',
  progress: 'running',
  done: 'done',
  skipped: 'skipped',
  failed: 'failed',
};

function waitingSteps(): StepView[] {
  return STEP_IDS.map((id) => ({ id, state: 'waiting', message: '', percent: null }));
}

/** A backend call's failure as a {@link CommandError}; anything else becomes `unknown`. */
export type ActionError = CommandError | { code: 'unknown'; detail: string };

export function actionError(error: unknown): ActionError {
  return isCommandError(error) ? error : { code: 'unknown', detail: String(error) };
}

export class Install {
  screen = $state<Screen>('start');
  setup = $state<Setup | null>(null);
  /** The install_hub.py to run: the one next to the app, or the one the user picked. */
  script = $state<string | null>(null);
  steps = $state<StepView[]>(waitingSteps());
  prompt = $state<PromptEvent | null>(null);
  /** Why the prompt's last answer was not sent. */
  promptError = $state<ActionError | null>(null);
  result = $state<ResultEvent | null>(null);
  failure = $state<Failure | null>(null);
  /** The last run was stopped (by the user, or at a prompt). */
  stopped = $state(false);
  /** Why the last start failed. */
  startError = $state<ActionError | null>(null);
  starting = $state(false);
  /** The "Stop the install?" dialog is open. */
  confirmingStop = $state(false);
  /** The installer's log lines of the current run, oldest first. */
  log = $state.raw<LogEntry[]>([]);
  /** The dialog was opened by closing the window: stopping also closes the app. */
  #closing = false;
  #nextLogId = 0;

  readonly running = $derived(this.screen === 'run');
  readonly writingHub = $derived(
    this.running &&
      this.steps.some((step) => WRITE_STEPS.includes(step.id) && step.state === 'running'),
  );
  readonly canStart = $derived(
    this.script !== null && this.setup?.python.status === 'found' && !this.starting,
  );
  /** Steps done or skipped, for the overall progress. */
  readonly finishedSteps = $derived(
    this.steps.filter((step) => step.state === 'done' || step.state === 'skipped').length,
  );

  readonly #backend: Backend;
  readonly #now: () => number;

  constructor(backend: Backend, now: () => number = Date.now) {
    this.#backend = backend;
    this.#now = now;
  }

  async load(): Promise<void> {
    this.setup = await this.#backend.setup();
    this.script ??= this.setup.script;
  }

  async chooseScript(): Promise<void> {
    const path = await this.#backend.pickScript();
    if (path !== null) this.script = path;
  }

  /** Starts a run, or runs again after a failure: the installer resumes on its own. */
  async start(): Promise<void> {
    if (!this.canStart || this.script === null) return;
    this.starting = true;
    this.startError = null;
    // Reset before starting: the first outputs can come before the start call returns.
    this.steps = waitingSteps();
    this.log = [];
    this.result = null;
    this.failure = null;
    this.stopped = false;
    this.screen = 'run';
    try {
      await this.#backend.start(this.script, (output) => this.receive(output));
    } catch (error) {
      this.startError = actionError(error);
      this.screen = 'start';
    } finally {
      this.starting = false;
    }
  }

  receive(output: Output): void {
    if (output.kind === 'failure') {
      this.#end('failed');
      this.failure = { kind: 'runner', code: output.code, detail: output.detail };
      return;
    }
    if (output.kind === 'stopped') {
      this.#stopped();
      return;
    }
    const event = output.event;
    switch (event.type) {
      case 'step':
        this.steps = this.steps.map((step) =>
          step.id === event.id
            ? {
                id: step.id,
                state: STEP_STATES[event.status],
                message: event.message,
                // The backend refuses a percentage on any status but progress.
                percent: event.percent ?? null,
              }
            : step,
        );
        break;
      case 'prompt':
        this.prompt = event;
        this.promptError = null;
        break;
      case 'log': {
        const { level, source, message } = event;
        const entry: LogEntry = {
          level,
          source,
          message,
          id: this.#nextLogId++,
          time: this.#now(),
        };
        this.log = [...this.log.slice(-(LOG_LINES - 1)), entry];
        break;
      }
      case 'result':
        if (event.status === 'cancelled') {
          this.#stopped();
        } else if (event.status === 'ok') {
          this.#end('done');
          this.result = event;
        } else if (event.error) {
          this.#end('failed');
          this.failure = { kind: 'step', error: event.error };
        }
        break;
    }
  }

  /** Answers or cancels the prompt; a cancelled prompt ends the run cleanly. */
  async reply(reply: Reply): Promise<void> {
    const answered = this.prompt;
    try {
      await this.#backend.answer(reply);
      // The next prompt can come before the answer call returns: keep it.
      if (this.prompt === answered) this.prompt = null;
      this.promptError = null;
    } catch (error) {
      this.promptError = actionError(error);
    }
  }

  /** Cancel: at once, unless the Hub is being written, which asks first. */
  requestStop(): void {
    if (this.writingHub) {
      this.confirmingStop = true;
    } else {
      void this.stop();
    }
  }

  /** The window is being closed during a run: same rule as Cancel, then the app closes. */
  requestClose(): void {
    this.#closing = true;
    if (this.writingHub) {
      this.confirmingStop = true;
    } else {
      void this.stop();
    }
  }

  keepInstalling(): void {
    this.confirmingStop = false;
    this.#closing = false;
  }

  async stop(): Promise<void> {
    this.confirmingStop = false;
    if (this.#closing) {
      await this.#backend.quit();
    } else {
      await this.#backend.cancel();
    }
  }

  /** Asks where to save the log and writes it there; returns the path, or null if dismissed. */
  async exportLog(fileName: string): Promise<string | null> {
    const path = await this.#backend.pickLogPath(fileName);
    if (path === null) return null;
    await this.#backend.exportLog(path);
    return path;
  }

  /** Closes the app (from the done screen). */
  async close(): Promise<void> {
    await this.#backend.quit();
  }

  async openWebUi(): Promise<void> {
    const url = this.result?.hub?.web_ui;
    if (url) await this.#backend.openUrl(url);
  }

  #stopped(): void {
    this.#end('start');
    this.stopped = true;
  }

  #end(screen: Screen): void {
    this.screen = screen;
    this.prompt = null;
    this.confirmingStop = false;
  }
}
