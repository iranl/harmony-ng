/**
 * The state of the installer window: which screen shows, the device being installed (a Hub or a
 * screen remote), the steps, the prompt waiting for an answer and how the last run ended. It turns
 * the backend's outputs into that state and the user's actions into backend calls.
 */
import {
  DEVICE_STEPS,
  type Backend,
  type CheckEvent,
  type CommandError,
  type Device,
  type FailureCode,
  type FoundHub,
  type LinkSpeed,
  type LogEvent,
  type Output,
  type PromptEvent,
  type Reply,
  type ResultError,
  type ResultEvent,
  type ScriptText,
  type Setup,
  type StartOptions,
  type StepEvent,
  type StepId,
  isCommandError,
} from './backend';
import { nextMeasure, type Measure } from './progress';

/**
 * `remote`: what to plug in before a remote is installed; `recovery`: how to put a Hub in USB
 * recovery before it is repaired; `diagnose`: the checks that install nothing. The other screens
 * serve every device.
 */
export type Screen = 'start' | 'remote' | 'recovery' | 'run' | 'done' | 'failed' | 'diagnose';
export type StepState = 'waiting' | 'running' | 'done' | 'skipped' | 'failed';

export interface StepView {
  id: StepId;
  state: StepState;
  /** The installer's last message for the step, until it sends one. */
  text: ScriptText | null;
  /** 0 to 100 while the installer reports it. */
  percent: number | null;
  /** A transfer's bytes or a wait's seconds while the installer counts them. */
  measure: Measure | null;
  /** A part a stop must not cut runs: a stop waits for its end (see {@link Install.uncut}). */
  uncut: boolean;
  /** The step takes a backup the user can skip. */
  skippable: boolean;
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

/**
 * A Hub run's `detect` that found the Hub on USB: the stock root over USB, or Harmony-NG on USB (the
 * Hub's USB network, 192.168.7.1, also where root already logs in).
 */
const HUB_ON_USB_KEYS = ['detect.usb', 'detect.usb_ng'];
const HUB_USB_NETWORK = '192.168.7.1';

/** The remote guide, for what the window does not say. */
export const REMOTE_GUIDE =
  'https://github.com/Harmony-NG/harmony-ng/blob/main/docs/FIRST_INSTALL_REMOTE.md';

/**
 * The steps that write to the device: stopping during one asks first. `root` writes the root access
 * (and on a Hub the Wi-Fi settings), and may flash Logitech's latest firmware.
 */
const WRITE_STEPS: readonly StepId[] = ['root', 'kernel6', 'deploy'];

/** What stopping does once confirmed: stop the run, close the app, or cancel the open prompt. */
type StopAction = 'cancel' | 'quit' | Extract<Reply, { cancel: true }>;

const STEP_STATES: Record<StepEvent['status'], StepState> = {
  start: 'running',
  progress: 'running',
  done: 'done',
  skipped: 'skipped',
  failed: 'failed',
};

function waitingSteps(device: Device): StepView[] {
  return DEVICE_STEPS[device].map((id) => ({
    id,
    state: 'waiting',
    text: null,
    percent: null,
    measure: null,
    uncut: false,
    skippable: false,
  }));
}

/** A backend call's failure as a {@link CommandError}; anything else becomes `unknown`. */
export type ActionError = CommandError | { code: 'unknown'; detail: string };

export function actionError(error: unknown): ActionError {
  return isCommandError(error) ? error : { code: 'unknown', detail: String(error) };
}

type InstallOptions = Exclude<StartOptions, { device: 'diagnose' }>;

/** The findings as the report's first lines: in English, for the issue it is attached to. */
function report(checks: readonly CheckEvent[]): string[] {
  const lines = checks.map(
    ({ status, group, id, message }) => `[${status}] ${group}.${id}: ${message}`,
  );
  return ['Harmony-NG installer diagnostics', ...lines, ''];
}

export class Install {
  screen = $state<Screen>('start');
  /** The device of the last run, or of the screen that starts the next one. */
  device = $state<Device>('hub');
  setup = $state<Setup | null>(null);
  /**
   * The install_hub.py to run: the one next to the app, or the one the user picked. A remote is
   * installed by the install_remote.py of its bundle.
   */
  script = $state<string | null>(null);
  steps = $state<StepView[]>(waitingSteps('hub'));
  prompt = $state<PromptEvent | null>(null);
  /** Why the prompt's last answer was not sent. */
  promptError = $state<ActionError | null>(null);
  result = $state<ResultEvent | null>(null);
  failure = $state<Failure | null>(null);
  /** The last run was stopped (by the user, or at a prompt). */
  stopped = $state(false);
  /** What the installer said when it stopped: its message and hint, if it sent them. */
  stopReason = $state<ResultError | null>(null);
  /** A second-hand Hub: the first deploy leaves the previous owner's setup out (--start-fresh). */
  startFresh = $state(false);
  /** Opt-in: the Linux 6.18 step also installs U-Boot-NG, USB recovery (--uboot-ng). */
  ubootNg = $state(false);
  /** The next run takes no backup (--no-backup): chosen for one device, never kept for another. */
  skipBackup = $state(false);
  /** A skip of the running backup was asked: the installer has not said yet what comes of it. */
  skipping = $state(false);
  /** The USB link's speed, as the last remote run measured it. */
  speed = $state<LinkSpeed | null>(null);
  /** The findings of the last diagnostics, in the order they came. */
  checks = $state.raw<CheckEvent[]>([]);
  /** The diagnostics run: they use the backend's one run, as an install does. */
  diagnosing = $state(false);
  /** Why the last diagnostics ended early: they could not start, or their script failed. */
  diagnosisError = $state<ActionError | Extract<Failure, { kind: 'runner' }> | null>(null);
  /** The user picked the script, rather than the app finding it next to itself. */
  scriptPicked = $state(false);
  /** Why the last start failed. */
  startError = $state<ActionError | null>(null);
  starting = $state(false);
  /** The "Stop the install?" dialog is open. */
  confirmingStop = $state(false);
  /**
   * A stop was sent and the run has not ended yet: the installer gives the running tool up to a
   * minute to clean up (unless {@link stoppingAtOnce}), and lets the Linux 6.18 write end its step.
   * `quit` closes the app then.
   */
  stopping = $state<'cancel' | 'quit' | null>(null);
  /** The stop under way ends the running step at once (see {@link stopKills}). */
  stoppingAtOnce = $state(false);
  /** The installer's log lines of the current run, oldest first. */
  log = $state.raw<LogEntry[]>([]);
  /** The Hubs the last search of the network found; null before one has ended. */
  hubs = $state.raw<FoundHub[] | null>(null);
  /** A search of the network is under way. */
  searching = $state(false);
  /**
   * A Hub is on USB, which the cable screen says to unplug: a Hub this window installed over USB, or
   * one install_remote.py --usb-state sees there when the cable screen opens.
   */
  hubOnUsb = $state(false);
  /** What the open "Stop the install?" dialog does when confirmed. */
  #stopAction: StopAction | null = null;
  /**
   * The address the last result named: given, typed or found by the root tool, and not checked
   * until root logs in over SSH. A new run inspects the Hub there and resumes if it answers.
   */
  #hubAddress = $state<string | null>(null);
  #nextLogId = 0;
  /** The last Hub run found the Hub on USB. */
  #hubInstalledOverUsb = false;
  /** The screen the diagnostics were opened from. */
  #diagnosedFrom: Screen = 'start';
  /** The latest search: an earlier one that ends after it is not shown. */
  #search = 0;

  readonly running = $derived(this.screen === 'run');
  readonly writingHub = $derived(
    this.running &&
      this.steps.some((step) => WRITE_STEPS.includes(step.id) && step.state === 'running'),
  );
  /**
   * A tool runs a part a stop must not cut (a kernel write): neither the installer nor the backend
   * ends it, so a stop asked now takes effect once that part has ended.
   */
  readonly uncut = $derived(this.running && this.steps.some((step) => step.uncut));
  /** A backup runs that the user can skip. */
  readonly canSkipBackup = $derived(this.running && this.steps.some((step) => step.skippable));
  /**
   * A stop now ends the running step at once, without cleanup: on Windows, unless it cancels the
   * open prompt, which lets the installer end on its own.
   */
  readonly stopKills = $derived(this.setup?.stop_mode === 'kill' && this.prompt === null);
  /** The repair of a Hub in USB recovery runs in the app: it needs the release, not Python. */
  readonly canStart = $derived(
    this.script !== null &&
      (this.device === 'recovery' || this.setup?.python.status === 'found') &&
      !this.starting,
  );
  /** Steps done or skipped, for the overall progress. */
  readonly finishedSteps = $derived(
    this.steps.filter((step) => step.state === 'done' || step.state === 'skipped').length,
  );

  /** The address the next run is given, until the user forgets it. */
  get hubAddress(): string | null {
    return this.#hubAddress;
  }

  readonly #backend: Backend;
  readonly #now: () => number;

  constructor(backend: Backend, now: () => number = Date.now) {
    this.#backend = backend;
    this.#now = now;
  }

  /** The window's clock, in milliseconds: when the installer's outputs arrive. */
  now(): number {
    return this.#now();
  }

  async load(): Promise<void> {
    this.setup = await this.#backend.setup();
    this.script ??= this.setup.script;
    void this.discover();
  }

  async chooseScript(): Promise<void> {
    const path = await this.#backend.pickScript();
    if (path !== null) {
      this.script = path;
      this.scriptPicked = true;
      void this.discover();
    }
  }

  /**
   * Looks for the Hubs on the network with the script, which needs Python: the start screen offers
   * each one. A search that fails finds none, and the install starts as before (USB, or an address).
   */
  async discover(): Promise<void> {
    if (this.script === null || this.setup?.python.status !== 'found') return;
    const search = ++this.#search;
    this.searching = true;
    let hubs: FoundHub[] = [];
    try {
      hubs = await this.#backend.discover(this.script);
    } catch {
      // Nothing to show: the search is a shortcut, the usual ways to start stay.
    }
    if (search !== this.#search) return;
    this.hubs = hubs;
    this.searching = false;
  }

  /**
   * Starts a Hub's run. The installer is given `hubIp`: a Hub found on the network, else the
   * address an earlier result named. It inspects the Hub there and skips what is done if it answers.
   */
  async start(hubIp: string | null = this.#hubAddress): Promise<void> {
    const { startFresh, skipBackup, ubootNg } = this;
    await this.#run({ device: 'hub', hubIp, startFresh, skipBackup, ubootNg });
  }

  /** Starts a remote's run: install_remote.py finds the remote on USB and skips what is done. */
  async startRemote(): Promise<void> {
    await this.#run({ device: 'remote', skipBackup: this.skipBackup });
  }

  /** Repairs the Hub in USB recovery with the Linux 6.18 system of this release. */
  async startRecovery(): Promise<void> {
    await this.#run({ device: 'recovery' });
  }

  /** Runs the last device's installer again, after a failure. */
  async retry(): Promise<void> {
    if (this.device === 'remote') await this.startRemote();
    else if (this.device === 'recovery') await this.startRecovery();
    else await this.start();
  }

  /** How to put a Hub in USB recovery, then its repair. */
  showRecovery(): void {
    this.device = 'recovery';
    this.stopped = false;
    this.startError = null;
    this.screen = 'recovery';
  }

  /** The cable screen: what to plug in (and to unplug: a Hub on USB), then the remote's run. */
  async showRemote(): Promise<void> {
    this.device = 'remote';
    this.skipBackup = false;
    this.stopped = false;
    this.startError = null;
    this.screen = 'remote';
    this.hubOnUsb = this.#hubInstalledOverUsb;
    if (this.script === null || this.setup?.python.status !== 'found') return;
    try {
      const seen = await this.#backend.usbState(this.script);
      this.hubOnUsb = this.#hubInstalledOverUsb || seen;
    } catch {
      // Nothing seen: the line shows for a Hub installed over USB only.
    }
  }

  /** Back to the start screen, for the Hub. */
  showStart(): void {
    this.device = 'hub';
    this.skipBackup = false;
    this.stopped = false;
    this.startError = null;
    this.screen = 'start';
  }

  /** The diagnostics, which start at once: what they find is what the screen is for. */
  async showDiagnostics(): Promise<void> {
    this.#diagnosedFrom = this.screen;
    this.screen = 'diagnose';
    await this.diagnose();
  }

  /** Back to the screen the diagnostics were opened from, as it was: a failure keeps its retry. */
  leaveDiagnostics(): void {
    this.screen = this.#diagnosedFrom;
  }

  /** Checks the way to the Hub and the remote; installs nothing. */
  async diagnose(): Promise<void> {
    if (!this.canStart || this.script === null || this.diagnosing) return;
    this.diagnosing = true;
    this.checks = [];
    this.log = [];
    this.diagnosisError = null;
    try {
      const options: StartOptions = { device: 'diagnose', hubIp: this.#hubAddress };
      await this.#backend.start(this.script, options, (output) => this.#diagnosed(output));
    } catch (error) {
      this.diagnosisError = actionError(error);
      this.diagnosing = false;
    }
  }

  async stopDiagnosis(): Promise<void> {
    await this.#backend.cancel();
  }

  /** An output of the diagnostics: findings and log lines, then their end. */
  #diagnosed(output: Output): void {
    if (output.kind === 'event' && output.event.type === 'check') {
      this.checks = [...this.checks, output.event];
    } else if (output.kind === 'event' && output.event.type === 'log') {
      this.#logged(output.event);
    } else if (output.kind !== 'event' || output.event.type === 'result') {
      this.diagnosing = false;
      if (output.kind === 'failure') {
        this.diagnosisError = { kind: 'runner', code: output.code, detail: output.detail };
      }
    }
  }

  async #run(options: InstallOptions): Promise<void> {
    if (!this.canStart || this.script === null) return;
    this.starting = true;
    this.startError = null;
    this.device = options.device;
    // Reset before starting: the first outputs can come before the start call returns.
    this.steps = waitingSteps(options.device);
    this.log = [];
    this.result = null;
    this.failure = null;
    this.stopped = false;
    this.stopReason = null;
    this.stopping = null;
    this.skipping = false;
    this.speed = null;
    this.screen = 'run';
    try {
      await this.#backend.start(this.script, options, (output) => this.receive(output));
    } catch (error) {
      this.startError = actionError(error);
      this.screen = this.#startScreen;
    } finally {
      this.starting = false;
    }
  }

  /** "Forget this address": the next run asks for the Hub again (the address may never have answered). */
  forgetHub(): void {
    this.#hubAddress = null;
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
        if (this.device === 'hub' && event.id === 'detect' && event.status === 'done') {
          this.#hubInstalledOverUsb =
            HUB_ON_USB_KEYS.includes(event.key ?? '') || event.params?.ip === HUB_USB_NETWORK;
        }
        this.steps = this.steps.map((step) =>
          step.id === event.id
            ? {
                id: step.id,
                state: STEP_STATES[event.status],
                text: { message: event.message, key: event.key, params: event.params },
                // The backend refuses a percentage, and uncut, on any status but progress.
                percent: event.percent ?? null,
                measure: nextMeasure(step.measure, event, this.#now()),
                uncut: event.uncut ?? false,
                skippable: event.skippable ?? false,
              }
            : step,
        );
        if (event.speed) this.speed = event.speed;
        // The backup went on to its end, or was skipped.
        if (!event.skippable) this.skipping = false;
        break;
      case 'prompt':
        // Once stopped, a prompt asked before the stop reached the installer is cancelled by the
        // backend: it is not shown.
        if (this.stopping) break;
        this.prompt = event;
        this.promptError = null;
        break;
      case 'log':
        this.#logged(event);
        break;
      case 'result':
        if (event.hub) this.#hubAddress = event.hub.address;
        if (event.speed) this.speed = event.speed;
        if (event.status === 'cancelled') {
          this.#stopped();
          this.stopReason = event.error ?? null;
        } else if (event.status === 'ok') {
          this.#end('done');
          this.result = event;
          this.skipBackup = false;
        } else if (event.error) {
          this.#end('failed');
          this.failure = { kind: 'step', error: event.error };
        }
        break;
    }
  }

  #logged({ level, source, message }: LogEvent): void {
    const entry: LogEntry = { level, source, message, id: this.#nextLogId++, time: this.#now() };
    this.log = [...this.log.slice(-(LOG_LINES - 1)), entry];
  }

  /**
   * Skips the backup under way: the installer stops it at once when another one of this device is
   * there, else asks first (a prompt).
   */
  async skipRunningBackup(): Promise<void> {
    this.skipping = true;
    try {
      await this.#backend.skipBackup();
    } catch {
      this.skipping = false; // Not asked: the backup goes on, and the button can be tried again.
    }
  }

  /**
   * Answers or cancels the prompt; a cancelled prompt ends the run cleanly. While the Hub is being
   * written, a cancel asks first, as Cancel does.
   */
  async reply(reply: Reply): Promise<void> {
    if ('cancel' in reply && this.writingHub) {
      this.#askToStop(reply);
      return;
    }
    await this.#send(reply);
  }

  async #send(reply: Reply): Promise<void> {
    const answered = this.prompt;
    // A cancelled tool question stops the tool the way Cancel does.
    if ('cancel' in reply) this.#markStopping('cancel');
    try {
      await this.#backend.answer(reply);
      // The next prompt can come before the answer call returns: keep it.
      if (this.prompt === answered) this.prompt = null;
      this.promptError = null;
      // "No" to going on without a backup: it goes on, and can be skipped again.
      this.skipping = false;
    } catch (error) {
      this.promptError = actionError(error);
    }
  }

  /** Cancel: at once, unless the Hub is being written, which asks first. */
  requestStop(): void {
    this.#askToStop('cancel');
  }

  /** The window is being closed during a run: same rule as Cancel, then the app closes. */
  requestClose(): void {
    this.#askToStop('quit');
  }

  keepInstalling(): void {
    this.confirmingStop = false;
    this.#stopAction = null;
  }

  /** Does what the stop dialog was opened for. */
  async stop(): Promise<void> {
    const action = this.#stopAction;
    this.keepInstalling();
    if (action === 'quit') {
      this.#markStopping('quit');
      await this.#backend.quit();
    } else if (action === 'cancel') {
      this.#markStopping('cancel');
      await this.#backend.cancel();
    } else if (action !== null) {
      await this.#send(action);
    }
  }

  #markStopping(action: 'cancel' | 'quit'): void {
    this.stoppingAtOnce = this.stopKills;
    this.stopping = action;
  }

  #askToStop(action: StopAction): void {
    this.#stopAction = action;
    if (this.writingHub) {
      this.confirmingStop = true;
    } else {
      void this.stop();
    }
  }

  /**
   * Asks where to save the log and writes it there, under what the diagnostics found on their
   * screen; returns the path, or null if dismissed.
   */
  async exportLog(fileName: string): Promise<string | null> {
    const path = await this.#backend.pickLogPath(fileName);
    if (path === null) return null;
    await this.#backend.exportLog(path, this.screen === 'diagnose' ? report(this.checks) : []);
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

  async openRemoteGuide(): Promise<void> {
    await this.#backend.openUrl(REMOTE_GUIDE);
  }

  /** The screen a run of the current device starts from, and goes back to when stopped. */
  get #startScreen(): Screen {
    return this.device === 'hub' ? 'start' : this.device;
  }

  #stopped(): void {
    this.#end(this.#startScreen);
    this.stopped = true;
  }

  #end(screen: Screen): void {
    this.screen = screen;
    this.prompt = null;
    this.stopping = null;
    this.keepInstalling();
  }
}
