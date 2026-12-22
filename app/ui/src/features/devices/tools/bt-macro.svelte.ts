import {
  BT_TEXT_MAX_BYTES,
  btHostState,
  btTypedAt,
  btReportUnsent,
  btTextRefused,
  sendBtKey,
  sendBtText,
  untypeableChars,
  type BtHub,
} from '../../../lib/services/bluetooth';
import { t } from '../../../lib/i18n/index.svelte';
import type { BtStatus, Device, DeviceCommand } from '../../../lib/services/types';
import { errorMessage } from '../../../lib/util/errors';

/** One step of a macro script (UI_INVENTORY 9.07). */
export type BtMacroStep =
  | { readonly op: 'text'; readonly text: string }
  | { readonly op: 'key'; readonly key: string }
  | { readonly op: 'wait'; readonly ms: number };

/** Why a script cannot run, and on which line (from 1). */
export type BtScriptError =
  | { readonly reason: 'empty' }
  | { readonly reason: 'syntax' | 'wait' | 'key' | 'text'; readonly line: number }
  | { readonly reason: 'chars'; readonly line: number; readonly chars: readonly string[] };

export const WAIT_MAX_MS = 10000;
/** The gap between steps the legacy studio used. */
export const DEFAULT_GAP_MS = 35;
/** A key name the Hub takes: at most 64 characters (docs/API.md 10.7). */
const KEY_MAX = 64;

const LINE = /^(TEXT|KEY|WAIT)(?:\s+(.*))?$/i;
// eslint-disable-next-line no-control-regex -- the Hub refuses control characters in a key name.
const CONTROL = /[\u0000-\u001f\u007f]/;

/**
 * Reads a script, one step a line, as the legacy studio (`parseBtScript`): `TEXT words` types
 * the words, `KEY name` taps a key, `WAIT ms` waits 0 to 10000 ms; blank lines and lines
 * starting with `#` are skipped. The whole script is checked before anything is sent, also what
 * the Hub would refuse: a text over 240 bytes, a key name over 64 characters, and the characters
 * `hub_btstack` would skip in a text.
 */
export function parseBtScript(script: string): BtMacroStep[] | BtScriptError {
  const steps: BtMacroStep[] = [];
  const lines = script.split(/\r?\n/);
  for (const [index, raw] of lines.entries()) {
    const line = index + 1;
    const trimmed = raw.trim();
    if (!trimmed || trimmed.startsWith('#')) continue;
    const match = LINE.exec(trimmed);
    const arg = match?.[2] ?? '';
    if (!match || !arg) return { reason: 'syntax', line };
    const op = match[1].toUpperCase();
    if (op === 'WAIT') {
      const ms = Number(arg);
      if (!/^\d+$/.test(arg) || ms > WAIT_MAX_MS) return { reason: 'wait', line };
      steps.push({ op: 'wait', ms });
    } else if (op === 'KEY') {
      if (arg.length > KEY_MAX || CONTROL.test(arg)) return { reason: 'key', line };
      steps.push({ op: 'key', key: arg });
    } else {
      if (new TextEncoder().encode(arg).length > BT_TEXT_MAX_BYTES) return { reason: 'text', line };
      const chars = untypeableChars(arg);
      if (chars.length > 0) return { reason: 'chars', line, chars };
      steps.push({ op: 'text', text: arg });
    }
  }
  return steps.length > 0 ? steps : { reason: 'empty' };
}

/** What is wrong with a script, for its field. */
export function btScriptErrorMessage(error: BtScriptError): string {
  if (error.reason === 'empty') return t('bt_tool.script_empty');
  if (error.reason === 'chars') {
    return t('bt_tool.script_chars', { line: error.line, chars: error.chars.join(' ') });
  }
  const messages = {
    syntax: 'bt_tool.script_syntax',
    wait: 'bt_tool.script_wait',
    key: 'bt_tool.script_key',
    text: 'bt_tool.script_text',
  } as const;
  return t(messages[error.reason], { line: error.line });
}

const SCRIPT_PREFIX = 'BT:SCRIPT:';

/** The script of a Bluetooth macro's code (docs/API.md 3.5); undefined for another code. */
export function btScriptOfCode(code: string): string | undefined {
  return code.startsWith(SCRIPT_PREFIX) ? code.slice(SCRIPT_PREFIX.length) : undefined;
}

/** The script of a saved Bluetooth macro (docs/API.md 3.5); undefined for another command. */
export function btScriptOf(command: DeviceCommand): string | undefined {
  return btScriptOfCode(command.raw ?? command.keyCode ?? '');
}

/** The devices with saved Bluetooth macros, each with them (UI_INVENTORY 9.09). */
export function savedMacros(
  devices: readonly Device[],
): { device: Device; macros: { command: DeviceCommand; script: string }[] }[] {
  return devices.flatMap((device) => {
    const macros = device.commands.flatMap((entry) => {
      if (typeof entry === 'string') return [];
      const script = btScriptOf(entry);
      return script === undefined ? [] : [{ command: entry, script }];
    });
    return macros.length > 0 ? [{ device, macros }] : [];
  });
}

export type BtMacroBlock = 'no_host' | 'not_connected' | 'no_keyboard' | 'ps3';

/** Why a macro cannot run on `host` (a name). */
export function macroBlockedMessage(reason: BtMacroBlock, host: string): string {
  const messages = {
    not_connected: 'bt_tool.run_not_connected',
    no_keyboard: 'bt_tool.run_no_keyboard',
    ps3: 'bt_tool.run_ps3',
    no_host: 'bt_tool.no_host',
  } as const;
  return t(messages[reason], { host });
}

/**
 * Why a macro cannot reach the host, though every step would be acked: `hub_btstack` drops a
 * text for a host that is not connected or has no keyboard page, and keeps only the first key
 * for a host it has to connect again; with no host paired there is none to connect. Unknown
 * until the Hub sends its status: then it runs.
 */
export function macroBlocked(
  steps: readonly BtMacroStep[],
  status: BtStatus | null,
  host: string | undefined,
): BtMacroBlock | null {
  const sends = steps.some(({ op }) => op !== 'wait');
  const state = btHostState(status, host);
  if (sends && state === 'disconnected') return status?.hosts.length ? 'not_connected' : 'no_host';
  for (const step of steps) {
    const refused = step.op === 'text' && btTextRefused(status, host, step.text);
    if (refused) return refused;
  }
  return null;
}

/**
 * How a run ended. `failed`: the step surely never left the Hub; `unsure`: no answer in time, or
 * the socket closed under it, so the host may have got it; `blocked`: the host could no longer
 * take the step (it went away during the run), which was not sent.
 */
export type BtMacroOutcome =
  | { readonly kind: 'done' }
  | { readonly kind: 'stopped' }
  | { readonly kind: 'failed' | 'unsure'; readonly step: number; readonly error: string }
  | { readonly kind: 'blocked'; readonly step: number; readonly reason: BtMacroBlock };

/** How a run on `host` (a name) ended, for a status line. */
export function macroOutcomeMessage(outcome: BtMacroOutcome, host: string): string {
  if (outcome.kind === 'done') return t('bt_tool.run_done');
  if (outcome.kind === 'stopped') return t('bt_tool.run_stopped');
  if (outcome.kind === 'blocked') {
    const error = macroBlockedMessage(outcome.reason, host);
    return t('bt_tool.run_failed', { step: outcome.step, error });
  }
  const message = outcome.kind === 'failed' ? 'bt_tool.run_failed' : 'bt_tool.run_unsure';
  return t(message, { step: outcome.step, error: outcome.error });
}

/**
 * Runs a macro from the app, step after step with a gap between them: the Hub has no route that
 * runs a script. A text is typed by the Hub after its ack, so the next step waits until the last
 * character went out ({@link btTypedAt}). Stop ends a run at once, in a wait, a gap or a text being
 * typed; a step already sent still goes out, so a text the Hub is typing ends its typing. A run
 * starts once the texts sent before it are typed: a stopped run's, or one from the keyboard's text
 * field. A step that fails ends the run, and so does a step the host can no longer take:
 * the Hub would ack it for a host that went away.
 */
export class BtMacroRun {
  running = $state(false);
  /** The step on its way, from 1. */
  step = $state(0);
  total = $state(0);
  outcome = $state<BtMacroOutcome | null>(null);

  /** Counts the runs: a stopped one sends nothing more. */
  private run = 0;
  private wake: (() => void) | null = null;
  private timer: ReturnType<typeof setTimeout> | undefined;

  constructor(private readonly ws: BtHub) {}

  async start(steps: readonly BtMacroStep[], gapMs: number, host?: string): Promise<void> {
    this.stop();
    const run = ++this.run;
    this.running = true;
    this.step = 0;
    this.total = steps.length;
    this.outcome = null;
    const live = () => run === this.run;
    for (const [index, step] of steps.entries()) {
      // A text sent before, from here or another screen, may still be typed: nothing may go out
      // in the middle of it. The check stays synchronous when there is none to wait for.
      const typing = step.op !== 'wait' && btTypedAt(this.ws) > Date.now();
      if (typing && !(await this.typed(live))) return;
      this.step = index + 1;
      const reason = step.op === 'wait' ? null : macroBlocked([step], this.ws.btStatus, host);
      if (reason) {
        this.finish({ kind: 'blocked', step: index + 1, reason });
        return;
      }
      try {
        if (step.op === 'wait') await this.pause(step.ms);
        else if (step.op === 'key') await sendBtKey(this.ws, step.key, 'tap', host);
        else {
          await sendBtText(this.ws, step.text, host);
          if (live()) await this.typed(live);
        }
      } catch (error) {
        if (!live()) return;
        const kind = btReportUnsent(error) ? 'failed' : 'unsure';
        this.finish({ kind, step: index + 1, error: errorMessage(error) });
        return;
      }
      if (!live()) return;
      if (index < steps.length - 1 && gapMs > 0) await this.pause(gapMs);
      if (!live()) return;
    }
    this.finish({ kind: 'done' });
  }

  stop(): void {
    if (!this.running) return;
    this.run += 1;
    clearTimeout(this.timer);
    this.wake?.();
    this.finish({ kind: 'stopped' });
  }

  /** Forgets how the last run ended; a run on its way goes on. */
  forget(): void {
    if (!this.running) this.outcome = null;
  }

  private finish(outcome: BtMacroOutcome): void {
    this.running = false;
    this.outcome = outcome;
  }

  /**
   * Waits until the texts sent so far are typed, again for one sent meanwhile; false once the run
   * is stopped.
   */
  private async typed(live: () => boolean): Promise<boolean> {
    while (btTypedAt(this.ws) > Date.now()) {
      await this.pause(btTypedAt(this.ws) - Date.now());
      if (!live()) return false;
    }
    return true;
  }

  /** Waits `ms`, or until Stop; nothing when it is not more than 0. */
  private pause(ms: number): Promise<void> {
    if (ms <= 0) return Promise.resolve();
    return new Promise((resolve) => {
      this.wake = () => {
        this.wake = null;
        resolve();
      };
      this.timer = setTimeout(() => this.wake?.(), ms);
    });
  }
}
