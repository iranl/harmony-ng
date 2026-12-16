/** The texts of the installer's errors and failures, in the current language. */
import { ti, type InstallerKey } from './i18n/index.svelte';
import type { StepId } from './backend';
import type { ActionError, Failure } from './install.svelte';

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
  io: 'failed.io',
};

/** What the failed screen says: the message, and a hint when there is one. */
export function failureText(failure: Failure): { message: string; hint?: string } {
  if (failure.kind === 'step') return { message: failure.error.message, hint: failure.error.hint };
  return { message: ti(RUNNER_FAILURES[failure.code]) };
}

/** A step's name. */
export function stepLabel(id: StepId): string {
  return ti(`steps.${id}` as const);
}
