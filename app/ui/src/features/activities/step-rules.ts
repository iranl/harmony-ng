import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import { isMacro } from '../../lib/services/commands';
import { commandIndex, commandOf, POWER_NAMES } from '../../lib/services/devices';
import type { HubStore } from '../../lib/services/hub.svelte';
import type { ActivityStep, Device, DeviceCommand } from '../../lib/services/types';
import { canConfirm, stateSource } from '../devices/devices';
import { readInputs } from '../devices/settings/device-inputs';
import { readSequence, stepUsesCommand } from './sequence';

/**
 * When a command step is over and what its failure does: its `complete` and `on_fail`
 * (docs/API.md 4.6, capability `fsm`). A step without them is over once sent, and its failure
 * does not stop the next steps.
 */

/** Whether the Hub runs the rules; an older one drops both fields on a save. */
export function hasStepRules(hub: Partial<Pick<HubStore, 'snapshot'>>): boolean {
  return hub.snapshot?.hub.capabilities.includes('fsm') ?? false;
}

/** The device's command a step names, as the Hub finds it; undefined for a raw Bluetooth code. */
function stepCommand(step: ActivityStep, device: Device | undefined): DeviceCommand | undefined {
  if (!device || !step.command || step.type.toLowerCase() === 'btcommand') return undefined;
  const commands = device.commands.map(commandOf);
  return commands[commandIndex(commands, step)];
}

/**
 * Whether the step may wait for a confirmation. The Hub refuses `acked` on any other but the few
 * whose answer never comes, which `canConfirm` leaves out.
 */
export function canWait(step: ActivityStep, device: Device | undefined): boolean {
  const command = stepCommand(step, device);
  return device !== undefined && command !== undefined && canConfirm(device, command);
}

/** Whether the step waits for a confirmation that its command never gets. */
export function hasLostWait(step: ActivityStep, device: Device | undefined): boolean {
  return step.complete === 'acked' && !canWait(step, device);
}

/** The step without such a wait, once its command changed. */
export function withoutLostWait(step: ActivityStep, device: Device): ActivityStep {
  return hasLostWait(step, device) ? withRule(step, 'complete', '') : step;
}

/** Bounds of the Hub (step_contract.h), and its wait for a condition stored without a time. */
export const VERIFY_MS = { min: 1000, max: 120000, default: 15000 };
/** A Bluetooth link stays open for some 20 s after its host turned off (docs/API.md 13.2). */
const LINK_OFF_MS = 30000;
/** How long the Hub takes a state for the old one after a power toggle (docs/API.md 4.6b). */
const OLD_STATE_MS = 45000;

/**
 * What the device's state can show after the step, as the conditions of a `verified` step
 * (config_store.c, `verify_problem`), the likeliest first; none when the Hub cannot know its
 * state. `turnsOff`: the step's sequence turns devices off.
 */
export function stateConditions(
  step: ActivityStep,
  device: Device | undefined,
  turnsOff = false,
): string[] {
  const source = device ? stateSource(device) : 'assumed';
  if (!device || source === 'assumed' || step.type.toLowerCase() === 'btcommand') return [];
  const command = stepCommand(step, device);
  const own = command && commandClass(device, command);
  const off = own === 'power_off' || (turnsOff && own !== 'power_on');
  const power = off ? ['off', 'on'] : ['on', 'off'];
  if (source === 'bt_link') return [...power, 'link_up'];
  if (source === 'probe') return power;

  const inputs = readInputs(device).filter(({ name }) => name !== '');
  const selected = inputs.filter((input) => stepUsesCommand(step, device.id, [input.command]));
  if (selected.length === 0) return [...power, ...inputs.map(inputCondition)];
  // One command selects every input of a Home Assistant device: the step's value says which.
  const byValue = device.type === 'HomeAssistant' && step.value !== undefined;
  const shown = byValue ? selected.filter(({ name }) => name === step.value) : selected;
  return [...shown.map(inputCondition), ...power];
}

/** How a condition names an input: `input=HDMI 1`. */
export const INPUT = 'input=';
const inputCondition = ({ name }: { name: string }): string => INPUT + name;

/** Whether the step waits for something that its device's state cannot show. */
export function hasLostState(step: ActivityStep, device: Device | undefined): boolean {
  return (
    step.complete === 'verified' &&
    device !== undefined &&
    !stateConditions(step, device).includes(step.verify?.condition ?? '')
  );
}

/** The step waiting for that condition, for as long as it did. */
export function withCondition(step: ActivityStep, device: Device, condition: string): ActivityStep {
  const late = condition === 'off' && stateSource(device) === 'bt_link';
  const verify = { ...(late && { timeout_ms: LINK_OFF_MS }), ...step.verify, condition };
  return { ...step, complete: 'verified', verify };
}

/** Whether a `verified` power toggle is over before a state that would send it again counts. */
export function endsBeforeResend(step: ActivityStep): boolean {
  return (
    step.complete === 'verified' && (step.verify?.timeout_ms ?? VERIFY_MS.default) <= OLD_STATE_MS
  );
}

/** The step with another rule; `''` is the default, which is stored as no field. */
export function withRule(
  step: ActivityStep,
  field: 'complete' | 'on_fail',
  value: string,
): ActivityStep {
  const next = { ...step };
  delete next[field];
  // The condition of a `verified` step means nothing without it, and the Hub refuses it alone.
  if (field === 'complete') delete next.verify;
  if (value !== '') next[field] = value;
  return next;
}

/** The device's turn-on or turn-off steps: the Hub sends them to it, whatever device they name. */
function powerStepsOf(device: Device, stored: Device['powerOnSequence']): ActivityStep[] {
  return readSequence(stored).map((step) => ({ ...step, deviceId: device.id }));
}

/** The command classes of docs/API.md 3.5 a second send does no harm to. */
const SAFE_CLASSES = ['power_on', 'power_off', 'input', 'wake'];
const CLASSES = [...SAFE_CLASSES, 'power_toggle', 'toggle', 'step', 'action'];
/** The names that are a `toggle` or a `step` without a class of their own (ha_command.h). */
const NOT_TWICE =
  /^(mute|playpause|record|(volume|channel)(up|down)|direction(up|down|left|right)|fastforward|rewind)$/i;

/** The command's own class, undefined when it has none. */
function ownClass(command: DeviceCommand): string | undefined {
  return CLASSES.find((known) => known === command.class);
}

/** Whether the device's turn-on or turn-off steps have a command of it that does only that. */
function hasDiscrete(device: Device, does: 'on' | 'off'): boolean {
  const stored = does === 'on' ? device.powerOnSequence : device.powerOffSequence;
  return powerStepsOf(device, stored).some((step) => {
    const command = stepCommand(step, device);
    if (!command) return false;
    const own = ownClass(command);
    return own ? own === `power_${does}` : POWER_NAMES[does].includes(command.name.toLowerCase());
  });
}

/**
 * The command's class (docs/API.md 3.5): its own, else by its name and the device's power steps.
 * One that both sequences name is the device's toggle, unless it stands beside discrete ones
 * (orchestrator_queue.c, `cmd_is_power`).
 */
function commandClass(device: Device, command: DeviceCommand): string {
  const own = ownClass(command);
  if (own) return own;
  const name = command.name.toLowerCase();
  const inBoth = [device.powerOnSequence, device.powerOffSequence].every((stored) =>
    powerStepsOf(device, stored).some((step) => stepUsesCommand(step, device.id, [name])),
  );
  const byUse = inBoth && !(hasDiscrete(device, 'on') && hasDiscrete(device, 'off'));
  if (POWER_NAMES.toggle.includes(name) || (byUse && device.type !== 'HomeAssistant')) {
    return 'power_toggle';
  }
  if (POWER_NAMES.on.includes(name)) return 'power_on';
  if (POWER_NAMES.off.includes(name)) return 'power_off';
  if (/^input./.test(name)) return 'input';
  return NOT_TWICE.test(name) ? 'step' : 'action';
}

/**
 * Whether `retry` sends a device's command again after a failure (orchestrator_queue.c,
 * `retry_rule`): always, only when the device's state shows that a power toggle did nothing, or
 * never, as for a volume key.
 */
export type Resend = 'always' | 'state' | 'never';

interface ResendOptions {
  /** The step is one of the device's own turn-on or turn-off steps. */
  powerSteps?: boolean;
  /** The step is `verified`: a sequence is then sent again as a whole, by its own class. */
  verified?: boolean;
}

function resendOf(
  device: Device,
  command: DeviceCommand,
  { powerSteps = false, verified = false }: ResendOptions = {},
): Resend {
  const own = commandClass(device, command);
  if (isMacro(command) && !verified) {
    // Each command of a sequence has the step's rule.
    const commands = device.commands.map(commandOf);
    const each = (command.macroSteps ?? []).map((step) => {
      const target = commands[commandIndex(commands, step)];
      return target && !isMacro(target) ? resendOf(device, target) : 'never';
    });
    if (each.includes('always')) return 'always';
    // The Hub compares a toggle in it with the state only where the step itself is to switch the
    // device: one of the device's power steps, or a sequence that is a power command.
    const switches = powerSteps || ['power_on', 'power_off', 'power_toggle'].includes(own);
    return switches && each.includes('state') ? 'state' : 'never';
  }
  if (own === 'power_toggle') {
    return stateSource(device) === 'assumed' ? 'never' : 'state';
  }
  if (SAFE_CLASSES.includes(own)) return 'always';
  if (own !== 'action' || command.class === 'action') return 'never';
  const name = command.name.toLowerCase();
  if (readInputs(device).some((input) => input.command.toLowerCase() === name)) return 'always';
  return isWakeKey(device, name) ? 'always' : 'never';
}

/** A key such as Home is what wakes the device when its turn-on steps have no power command. */
function isWakeKey(device: Device, name: string): boolean {
  const powerOn = powerStepsOf(device, device.powerOnSequence);
  return (
    powerOn.some((step) => stepUsesCommand(step, device.id, [name])) &&
    !powerOn.some((step) => {
      // One the device no longer has counts by its name, as in `stepPowers`.
      const sent =
        stepCommand(step, device) ??
        (device.type === 'HomeAssistant' ? undefined : { name: step.command ?? '' });
      return (
        sent !== undefined && ['power_on', 'power_toggle'].includes(commandClass(device, sent))
      );
    })
  );
}

const POWER_CLASSES = ['power_on', 'power_off', 'power_toggle', 'wake'];

/**
 * Whether the command switches the device or wakes it, itself or as a part of a sequence, which the
 * Hub refuses in a branch of an `If` step (orchestrator_queue.c, `branch_power`).
 */
export function powersDevice(device: Device, command: DeviceCommand): boolean {
  if (POWER_CLASSES.includes(commandClass(device, command))) return true;
  if (isWakeKey(device, command.name)) return true;
  const commands = device.commands.map(commandOf);
  return (command.macroSteps ?? []).some((step) => {
    const target = commands[commandIndex(commands, step)];
    return target !== undefined && !isMacro(target) && powersDevice(device, target);
  });
}

/** The same of the command a step sends; one the device no longer has counts by its name. */
export function stepPowers(step: ActivityStep, device: Device): boolean {
  if (!step.command || step.type.toLowerCase() === 'btcommand') return false;
  const command = stepCommand(step, device);
  // A Home Assistant device's commands count by their class, never by the name alone.
  if (!command && device.type === 'HomeAssistant') return false;
  return powersDevice(device, command ?? { name: step.command });
}

/** `powerSteps`: the step is one of the device's own turn-on or turn-off steps. */
export function resend(step: ActivityStep, device: Device | undefined, powerSteps = false): Resend {
  const command = stepCommand(step, device);
  const verified = step.complete === 'verified';
  return device && command ? resendOf(device, command, { powerSteps, verified }) : 'never';
}

const RULE_TEXTS = {
  acked: 'activity_editor.rule_acked',
  verified: 'activity_editor.rule_verified',
  retry: 'activity_editor.rule_retry',
  ask: 'activity_editor.rule_ask',
  abort: 'activity_editor.rule_abort',
} as const satisfies Record<string, MessageKey>;
export type StepRule = keyof typeof RULE_TEXTS;

/** The rules of a step that do something; none for a step that runs as it always did. */
export function stepRules(
  step: ActivityStep,
  device: Device | undefined,
  powerSteps = false,
): StepRule[] {
  const rules: StepRule[] = [];
  if (step.complete === 'acked' && canWait(step, device)) rules.push('acked');
  if (step.complete === 'verified' && stateConditions(step, device).length > 0) {
    rules.push('verified');
  }
  if (step.on_fail === 'retry' && resend(step, device, powerSteps) !== 'never') rules.push('retry');
  if (step.on_fail === 'ask') rules.push('ask');
  if (step.on_fail === 'abort') rules.push('abort');
  return rules;
}

/** A condition as the editor offers it; one of a later version by its stored value. */
export function conditionLabel(condition: string): string {
  if (condition === 'on') return t('devices.state_on');
  if (condition === 'off') return t('devices.state_off');
  if (condition === 'link_up') return t('activity_editor.state_link');
  if (condition === 'available') return t('activity_editor.state_available');
  if (!condition.startsWith(INPUT)) return condition;
  return t('activity_editor.state_input', { input: condition.slice(INPUT.length) });
}

/** "Waits for confirmation · Stops if it fails"; `condition` is what a `verified` step waits for. */
export function rulesText(rules: readonly StepRule[], condition?: string): string {
  return rules
    .map((rule) =>
      rule === 'verified' && condition
        ? t('activity_editor.rule_verified_for', { state: conditionLabel(condition) })
        : t(RULE_TEXTS[rule]),
    )
    .join(' · ');
}
