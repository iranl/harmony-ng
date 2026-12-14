import type { MessageKey } from '../../../lib/i18n/index.svelte';

export type StepId = 'name' | 'devices' | 'inputs' | 'sequences' | 'review';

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
 * The wizard's steps. An activity's sequences are not one of them: Review opens them under
 * Advanced. The Buttons step (default key bindings and the control roles behind them) comes with
 * lot 07, which owns the key maps, between Inputs and Review (docs/UI_DESIGN.md 7.4). Power Off has
 * its steps only.
 */
export function wizardSteps(powerOff: boolean): StepId[] {
  return powerOff ? ['sequences', 'review'] : ['name', 'devices', 'inputs', 'review'];
}
