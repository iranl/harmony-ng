import type { MessageKey } from '../../../lib/i18n/index.svelte';

export type StepId = 'name' | 'devices' | 'inputs' | 'buttons' | 'sequences' | 'review';

/** Each step's segment label, its question and its line of help (docs/UI_DESIGN.md 10.2). */
export const STEP_TITLES: Record<
  StepId,
  { label: MessageKey; question: MessageKey; help: MessageKey }
> = {
  name: {
    label: 'activity_editor.step_name',
    question: 'activity_editor.name_question',
    help: 'activity_editor.name_help',
  },
  devices: {
    label: 'activity_editor.step_devices',
    question: 'activity_editor.devices_question',
    help: 'activity_editor.devices_help',
  },
  inputs: {
    label: 'activity_editor.step_inputs',
    question: 'activity_editor.inputs_question',
    help: 'activity_editor.inputs_help',
  },
  buttons: {
    label: 'activity_editor.step_buttons',
    question: 'activity_editor.buttons_question',
    help: 'activity_editor.buttons_help',
  },
  sequences: {
    label: 'activity_editor.step_sequences',
    question: 'activity_editor.sequences_question',
    help: 'activity_editor.sequences_help',
  },
  review: {
    label: 'activity_editor.step_review',
    question: 'activity_editor.review_question',
    help: 'activity_editor.review_help',
  },
};

/**
 * The wizard's five steps (docs/UI_DESIGN.md 7.4). An activity's sequences are not one of them:
 * Review opens them under Advanced. Power Off has its steps only.
 */
export function wizardSteps(powerOff: boolean): StepId[] {
  return powerOff ? ['sequences', 'review'] : ['name', 'devices', 'inputs', 'buttons', 'review'];
}

export type SequenceId = 'start' | 'stop';

/**
 * The label and help of each stored sequence. Power Off's run at other times than an activity's
 * (orch_build_steps() in payload/source/orchestrator_queue.c): its start sequence when everything
 * turns off, its stop sequence when an activity starts from Power Off, before that activity's
 * devices are turned on.
 */
export function sequenceTexts(
  powerOff: boolean,
): Record<SequenceId, { label: MessageKey; help: MessageKey }> {
  return powerOff
    ? {
        start: {
          label: 'activity_editor.power_off_enter_steps',
          help: 'activity_editor.power_off_enter_help',
        },
        stop: {
          label: 'activity_editor.power_off_leave_steps',
          help: 'activity_editor.power_off_leave_help',
        },
      }
    : {
        start: { label: 'activity_editor.turn_on_steps', help: 'activity_editor.turn_on_help' },
        stop: { label: 'activity_editor.turn_off_steps', help: 'activity_editor.turn_off_help' },
      };
}
