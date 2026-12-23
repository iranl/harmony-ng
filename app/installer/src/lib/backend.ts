/**
 * The app's backend (src-tauri) as the UI sees it: the events of `install_hub.py --json` and
 * `install_remote.py --json` (contract version 1, docs/INSTALL_HUB_EVENTS.md and
 * src-tauri/src/contract.rs) and the commands that run them.
 */
import { Channel, invoke } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';
import { open, save } from '@tauri-apps/plugin-dialog';
import { openUrl } from '@tauri-apps/plugin-opener';

/** The install steps, in the order the installer runs them. */
export const STEP_IDS = [
  'detect',
  'network',
  'wifi',
  'root',
  'backup',
  'kernel6',
  'deploy',
  'verify',
] as const;
export type StepId = (typeof STEP_IDS)[number];

/**
 * What the window installs: a Hub (install_hub.py), a screen remote (install_remote.py), or a Hub in
 * USB recovery, which the app repairs itself (src-tauri/src/recovery.rs).
 */
export type Device = 'hub' | 'remote' | 'recovery';

/** The steps of each device's installer, in order: the remote's USB network, the Hub's Wi-Fi. */
export const DEVICE_STEPS: Readonly<Record<Device, readonly StepId[]>> = {
  hub: STEP_IDS.filter((id) => id !== 'network'),
  remote: STEP_IDS.filter((id) => id !== 'wifi'),
  recovery: ['detect', 'kernel6', 'verify'],
};
export type StepStatus = 'start' | 'progress' | 'done' | 'skipped' | 'failed';

/** A message key and its params; a param can be a message itself. */
export interface Message {
  key: string;
  params?: Params;
}

/**
 * The params of a message key. As they come from the installer, unchecked: a param the window
 * cannot use makes it show the installer's English.
 */
export type Params = Readonly<Record<string, unknown>>;

/** A text the installer sends in English, with the message key the window translates it by. */
export interface ScriptText {
  message: string;
  key?: string;
  params?: Params;
}

export interface StepEvent extends ScriptText {
  type: 'step';
  id: StepId;
  status: StepStatus;
  percent?: number;
  /** Only with `progress`: the bytes a transfer (a backup, an upload, a flash write) has moved. */
  done_bytes?: number;
  /** With `done_bytes`, when the installer knows the transfer's total. */
  total_bytes?: number;
  /** Only with `progress`, never with `done_bytes`: the seconds a wait (the first boot) has run. */
  elapsed_s?: number;
  /** With `elapsed_s`: the seconds the installer waits at most. */
  limit_s?: number;
  /** Only with `progress`: a part a stop must not cut (a kernel write) runs until the step's next event. */
  uncut?: boolean;
  /** Only with `progress`: a backup the user can skip runs until the step's next event. */
  skippable?: boolean;
  /** Only with `progress`: the USB link's speed, once a tool has measured it. */
  speed?: LinkSpeed;
}

export interface Choice {
  value: string;
  label: string;
  key?: string;
  /** The params of `key`: a Hub found on the network names its name and address. */
  params?: Params;
}

export type PromptKind = 'text' | 'secret' | 'choice' | 'confirm';

export interface PromptEvent {
  type: 'prompt';
  id: string;
  kind: PromptKind;
  label: string;
  /** None for a tool's question the installer does not know: its own words are shown. */
  key?: string;
  params?: Params;
  choices?: Choice[];
  /** The answer offered first: a boolean for `confirm`, text for `text` and `choice`; never for `secret`. */
  default?: string | boolean;
}

export type LogLevel = 'debug' | 'info' | 'warn' | 'error';
/**
 * A tool's own output, a USB, SSH or HTTP request sent, the mDNS and SSDP questions, or a reply of
 * the Hub or the remote.
 */
export type LogSource = 'tool' | 'usb' | 'ssh' | 'hub' | 'http' | 'lan' | 'remote';

export interface LogEvent {
  type: 'log';
  level: LogLevel;
  source?: LogSource;
  message: string;
}

export interface ResultError extends ScriptText {
  step: StepId;
  code: string;
  hint?: string;
  hint_key?: string;
  hint_params?: Params;
}

/** A USB link's measured speed, in KB/s each way; `slow` below 250 KB/s either way. */
export interface LinkSpeed {
  up_kbps: number;
  down_kbps: number;
  slow: boolean;
}

export interface ResultEvent {
  type: 'result';
  status: 'ok' | 'failed' | 'cancelled';
  hub?: { address: string; web_ui?: string };
  /** Only with `ok`, from install_remote.py: its remote_ui's version, and whether it is paired. */
  remote?: { address: string; version?: string; paired: boolean };
  backup?: string;
  /** `none`: a backup that is the way back was skipped, and none is on the computer. */
  rollback?: 'none';
  /** From install_remote.py: the USB link, as the first tool that backed up measured it. */
  speed?: LinkSpeed;
  /** The end of the diagnostics, which install nothing: no `hub`, no `remote`. */
  diagnosed?: true;
  error?: ResultError;
}

/** What a finding of the diagnostics is about, in the order they are checked. */
export const CHECK_GROUPS = ['computer', 'hub', 'remote'] as const;
export type CheckGroup = (typeof CHECK_GROUPS)[number];
/** `info` is neither good nor bad: a version, or a device that is not there. */
export type CheckStatus = 'ok' | 'info' | 'warn' | 'fail';

/** A finding of the diagnostics (diagnose.py); `id` is unique within its group. */
export interface CheckEvent extends ScriptText {
  type: 'check';
  group: CheckGroup;
  id: string;
  status: CheckStatus;
}

export type InstallEvent = StepEvent | PromptEvent | LogEvent | ResultEvent | CheckEvent;

/**
 * A Hub that answered on the network (`install_hub.py --discover`): Harmony-NG (`ng`, updated over
 * the network) or the stock firmware (`stock`, installed at its address). Its name and version come
 * from the network: they are shown as text.
 */
export interface FoundHub {
  kind: 'ng' | 'stock';
  address: string;
  name: string;
  version?: string;
}

export type FailureCode = 'invalid_line' | 'unsupported_version' | 'no_result';

/** What a run sends. It ends with a `result` event, a `failure` or `stopped`. */
export type Output =
  | { kind: 'event'; event: InstallEvent }
  | { kind: 'failure'; code: FailureCode; detail: string }
  | { kind: 'stopped' };

export type Reply = { id: string; value: string | boolean } | { id: string; cancel: true };

export type PythonStatus =
  /** `bundled`: the archive's own Python, nothing the computer must have. */
  | { status: 'found'; version: string; bundled: boolean }
  | { status: 'missing' }
  | { status: 'too_old'; version: string };

export interface Setup {
  /** The script found next to the app, or null. */
  script: string | null;
  python: PythonStatus;
  /** How a stop ends the running step: `kill` on Windows, at once unless a prompt is open. */
  stop_mode: 'graceful' | 'kill';
}

/** A command's failure, as src-tauri's `CommandError` serialises it. */
export type CommandError =
  | { code: 'python_missing' }
  | { code: 'python_too_old'; version: string }
  | { code: 'script_missing'; path: string }
  | { code: 'busy' }
  | { code: 'spawn'; detail: string }
  | { code: 'reply'; detail: string }
  | { code: 'no_log' }
  | { code: 'write'; detail: string };

/** What a run is started with: the device, and the Hub's options. */
export type StartOptions =
  | {
      device: 'hub';
      /** The address an earlier result named, so the new run inspects that Hub and resumes. */
      hubIp: string | null;
      /** A second-hand Hub: the deploy leaves the previous owner's devices and activities out. */
      startFresh: boolean;
      /** No stock backup; the installer asks before it goes without one. */
      skipBackup: boolean;
      /** Opt-in: also install U-Boot-NG, the USB recovery bootloader (Harmony Hub only). */
      ubootNg: boolean;
    }
  /** install_remote.py, beside install_hub.py: every remote answers at the same address. */
  | {
      device: 'remote';
      /** No new backup; the installer asks when none of this remote is on the computer. */
      skipBackup: boolean;
    }
  /** The repair of a Hub in USB recovery, with the Linux 6.18 system of the release of the script. */
  | { device: 'recovery' }
  /** diagnose.py, beside install_hub.py: checks the Hub at `hubIp`, else one it finds, and a remote. */
  | { device: 'diagnose'; hubIp: string | null };

/** Everything the UI asks of the backend; tests give their own. */
export interface Backend {
  setup(): Promise<Setup>;
  /** Runs `script` (install_hub.py), or for a remote the install_remote.py of its bundle. */
  start(script: string, options: StartOptions, onOutput: (output: Output) => void): Promise<void>;
  /** The Hubs on the network, as `script` finds them in a few seconds; it changes nothing. */
  discover(script: string): Promise<FoundHub[]>;
  /** Whether a Harmony Hub is on USB, as the install_remote.py beside `script` sees it; read-only. */
  usbState(script: string): Promise<boolean>;
  answer(reply: Reply): Promise<void>;
  cancel(): Promise<void>;
  /** Skips the backup under way; the installer asks first when there is no other one. */
  skipBackup(): Promise<void>;
  /** Writes the last run's log to `path`, under the lines of `summary`. */
  exportLog(path: string, summary: readonly string[]): Promise<void>;
  /** Stops a run and closes the app. */
  quit(): Promise<void>;
  /** Asks the user for install_hub.py; null when they close the dialog. */
  pickScript(): Promise<string | null>;
  /** Asks the user where to save the log; null when they close the dialog. */
  pickLogPath(name: string): Promise<string | null>;
  openUrl(url: string): Promise<void>;
  /** Calls `handler` when the window is closed during a run, which stays open. */
  onCloseRequested(handler: () => void): Promise<() => void>;
}

export function isCommandError(value: unknown): value is CommandError {
  return (
    typeof value === 'object' && value !== null && typeof Reflect.get(value, 'code') === 'string'
  );
}

/** The backend of the desktop app, over Tauri's IPC. */
export const tauriBackend: Backend = {
  setup: () => invoke<Setup>('setup'),
  start: (script, options, onOutput) => {
    const onOutputChannel = new Channel<Output>(onOutput);
    if (options.device === 'recovery') {
      return invoke('start_recovery', { script, onOutput: onOutputChannel });
    }
    return invoke('start', { script, options, onOutput: onOutputChannel });
  },
  discover: (script) => invoke<FoundHub[]>('discover', { script }),
  usbState: (script) => invoke<boolean>('usb_state', { script }),
  answer: (reply) => invoke('answer', { reply }),
  cancel: () => invoke('cancel'),
  skipBackup: () => invoke('skip_backup'),
  exportLog: (path, summary) => invoke('export_log', { path, summary }),
  quit: () => invoke('quit'),
  pickScript: async () => {
    const path = await open({
      multiple: false,
      directory: false,
      filters: [{ name: 'install_hub.py', extensions: ['py'] }],
    });
    return typeof path === 'string' ? path : null;
  },
  pickLogPath: (name) =>
    save({ defaultPath: name, filters: [{ name: 'Log', extensions: ['log'] }] }),
  openUrl: (url) => openUrl(url),
  onCloseRequested: (handler) => listen('close-requested', handler),
};
