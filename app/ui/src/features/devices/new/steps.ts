import type { MessageKey } from '../../../lib/i18n/index.svelte';

export type StepId = 'type' | 'details' | 'icon' | 'template' | 'setup' | 'commands';

/** Each step's segment label, its question and its line of help (docs/UI_DESIGN.md 10.2). */
export const STEP_TITLES: Record<
  StepId,
  { label: MessageKey; question: MessageKey; help: MessageKey }
> = {
  type: {
    label: 'device_new.step_type',
    question: 'device_new.type_question',
    help: 'device_new.type_help',
  },
  details: {
    label: 'device_new.step_details',
    question: 'device_new.details_question',
    help: 'device_new.details_help',
  },
  icon: {
    label: 'device_new.step_icon',
    question: 'device_new.icon_question',
    help: 'device_new.icon_help',
  },
  template: {
    label: 'device_new.step_template',
    question: 'device_new.template_question',
    help: 'device_new.template_help',
  },
  setup: {
    label: 'device_new.step_setup',
    question: 'device_new.setup_question',
    help: 'device_new.setup_help',
  },
  commands: {
    label: 'devices.commands',
    question: 'device_new.commands_question',
    help: 'device_new.commands_help',
  },
};

/**
 * The wizard's steps: a device of a type, or one from a template (docs/UI_INVENTORY.md 7.1.05).
 * The Hub creates the device at the end of the third one; Commands follows for a device that
 * comes without any (`needsCommands`).
 */
export function wizardSteps(fromTemplate: boolean, commands: boolean): StepId[] {
  return [
    'type',
    ...(fromTemplate ? (['template', 'setup'] as const) : (['details', 'icon'] as const)),
    ...(commands ? (['commands'] as const) : []),
  ];
}
