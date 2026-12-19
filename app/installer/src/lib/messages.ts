/** The texts of the installer's errors and failures, in the current language. */
import { lookup, ti, type InstallerKey } from './i18n/index.svelte';
import type { Device, Message, Params, ResultError, ScriptText, StepId } from './backend';
import type { ActionError, Failure } from './install.svelte';

function isMessage(value: unknown): value is Message {
  return (
    typeof value === 'object' && value !== null && typeof Reflect.get(value, 'key') === 'string'
  );
}

/**
 * The window's text for an installer message key, its placeholders filled with the params (a
 * param that is a message is translated first); undefined when the window has no text for the
 * key or for a param, or a placeholder has no param.
 */
function translate(key: string, params: Params = {}): string | undefined {
  const template = lookup(`script.${key}`);
  if (template === undefined) return undefined;
  let complete = true;
  const text = template.replace(/\{(\w+)\}/g, (match, name: string) => {
    const value: unknown = params[name];
    const filled =
      typeof value === 'string' || typeof value === 'number'
        ? String(value)
        : isMessage(value)
          ? translate(value.key, value.params)
          : undefined;
    complete &&= filled !== undefined;
    return filled ?? match;
  });
  return complete ? text : undefined;
}

/**
 * A text of the installer in the current language, by its message key; the installer's English
 * when the window cannot translate it (no key, or a key or param of a newer installer).
 */
export function scriptText(english: string, key?: string, params?: Params): string {
  return (key === undefined ? undefined : translate(key, params)) ?? english;
}

/** A step's message, an error's message, in the current language. */
export function messageText(text: ScriptText): string {
  return scriptText(text.message, text.key, text.params);
}

/** What the installer said when it failed or stopped: its message, and its hint when it sent one. */
export function errorText(error: ResultError): { message: string; hint?: string } {
  return {
    message: messageText(error),
    hint:
      error.hint === undefined
        ? undefined
        : scriptText(error.hint, error.hint_key, error.hint_params),
  };
}

/** A backend call's failure, for a banner or a prompt. */
export function actionErrorText(error: ActionError): string {
  switch (error.code) {
    case 'python_missing':
      return ti('errors.python_missing');
    case 'python_too_old':
      return ti('errors.python_too_old', { version: error.version });
    case 'script_missing':
      return ti('errors.script_missing', { path: error.path });
    case 'busy':
      return ti('errors.busy');
    case 'spawn':
      return ti('errors.spawn', { detail: error.detail });
    case 'no_log':
      return ti('errors.unknown', { detail: error.code });
    case 'reply':
    case 'write':
    case 'unknown':
      return ti('errors.unknown', { detail: error.detail });
  }
}

const RUNNER_FAILURES: Record<Extract<Failure, { kind: 'runner' }>['code'], InstallerKey> = {
  invalid_line: 'failed.invalid_line',
  unsupported_version: 'failed.unsupported_version',
  no_result: 'failed.no_result',
};

/** What the failed screen says: the message, and a hint when there is one. */
export function failureText(failure: Failure): { message: string; hint?: string } {
  if (failure.kind === 'step') return errorText(failure.error);
  return { message: ti(RUNNER_FAILURES[failure.code]) };
}

/** A step's name, for the device it installs (`network` is the remote's alone). */
export function stepLabel(id: StepId, device: Device): string {
  if (id === 'network' || (device === 'remote' && id !== 'wifi')) {
    return ti(`steps_remote.${id}` as const);
  }
  return ti(`steps.${id}` as const);
}
