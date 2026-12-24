import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import type { DraftProblem, ProblemCode } from '../draft';
import { sequenceTexts } from './steps';

const PROBLEM_KEYS: Record<ProblemCode, MessageKey> = {
  name_missing: 'activity_editor.problem_name_missing',
  device_missing: 'activity_editor.problem_device_missing',
  step_device_missing: 'activity_editor.problem_step_device_missing',
  step_command_missing: 'activity_editor.problem_step_command_missing',
  step_command_unknown: 'activity_editor.problem_step_command_unknown',
  step_device_outside: 'activity_editor.problem_step_device_outside',
  step_unconfirmed: 'activity_editor.problem_step_unconfirmed',
  step_unverified: 'activity_editor.problem_step_unverified',
  input_twice: 'activity_editor.problem_input_twice',
  switched_twice: 'activity_editor.problem_switched_twice',
};

/** What a check found, and where: "Turn on, step 1: choose a command." */
export function problemText(problem: DraftProblem, powerOff: boolean): string {
  return t(PROBLEM_KEYS[problem.code], {
    sequence: t(sequenceTexts(powerOff)[problem.sequence ?? 'start'].label),
    step: problem.step ?? '',
    device: problem.device ?? '',
    command: problem.command ?? '',
  });
}
