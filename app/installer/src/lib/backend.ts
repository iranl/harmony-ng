/**
 * The app's backend (src-tauri) as the UI sees it: the events of `install_hub.py --json`
 * (contract version 1, docs/INSTALL_HUB_EVENTS.md and src-tauri/src/contract.rs) and the commands
 * that run it.
 */
import { Channel, invoke } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';
import { open, save } from '@tauri-apps/plugin-dialog';
import { openUrl } from '@tauri-apps/plugin-opener';

/** The install steps, in the order the installer runs them. */
export const STEP_IDS = [
  'detect',
  'wifi',
  'root',
  'backup',
  'kernel6',
  'deploy',
  'verify',
] as const;
export type StepId = (typeof STEP_IDS)[number];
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
/** A tool's own output, a USB, SSH or HTTP request sent, the mDNS and SSDP questions, or a Hub reply. */
export type LogSource = 'tool' | 'usb' | 'ssh' | 'hub' | 'http' | 'lan';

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

export interface ResultEvent {
  type: 'result';
  status: 'ok' | 'failed' | 'cancelled';
  hub?: { address: string; web_ui?: string };
  backup?: string;
  error?: ResultError;
}

export type InstallEvent = StepEvent | PromptEvent | LogEvent | ResultEvent;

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

/** What a run is started with. */
export interface StartOptions {
  /** The address an earlier result named, so the new run inspects that Hub and resumes. */
  hubIp: string | null;
  /** A second-hand Hub: the deploy leaves the previous owner's devices and activities out. */
  startFresh: boolean;
}

/** The remote tools, in the order a stock remote needs them (src-tauri/src/remote.rs). */
export const REMOTE_TOOLS = ['root', 'kernel6', 'deploy'] as const;
export type RemoteTool = (typeof REMOTE_TOOLS)[number];

/** How a remote tool was started: in a terminal window, or as a command for the user to run. */
export type ToolOpened =
  { kind: 'terminal' } | { kind: 'manual'; command: string; detail: string | null };

/** Everything the UI asks of the backend; tests give their own. */
export interface Backend {
  setup(): Promise<Setup>;
  start(script: string, options: StartOptions, onOutput: (output: Output) => void): Promise<void>;
  /** The Hubs on the network, as `script` finds them in a few seconds; it changes nothing. */
  discover(script: string): Promise<FoundHub[]>;
  answer(reply: Reply): Promise<void>;
  cancel(): Promise<void>;
  exportLog(path: string): Promise<void>;
  /** Stops a run and closes the app. */
  quit(): Promise<void>;
  /** Asks the user for install_hub.py; null when they close the dialog. */
  pickScript(): Promise<string | null>;
  /** Asks the user where to save the log; null when they close the dialog. */
  pickLogPath(name: string): Promise<string | null>;
  openUrl(url: string): Promise<void>;
  /**
   * Opens a remote tool in a terminal window, from the release folder of `hubScript`;
   * `closeText` asks to press Enter once the tool has ended.
   */
  openRemoteTool(tool: RemoteTool, hubScript: string, closeText: string): Promise<ToolOpened>;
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
    return invoke('start', { script, options, onOutput: onOutputChannel });
  },
  discover: (script) => invoke<FoundHub[]>('discover', { script }),
  answer: (reply) => invoke('answer', { reply }),
  cancel: () => invoke('cancel'),
  exportLog: (path) => invoke('export_log', { path }),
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
  openRemoteTool: (tool, hubScript, closeText) =>
    invoke<ToolOpened>('open_remote_tool', { tool, hubScript, closeText }),
  onCloseRequested: (handler) => listen('close-requested', handler),
};
