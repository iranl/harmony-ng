import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import { isMacro } from '../../lib/services/commands';
import { commandIndex, commandOf, POWER_NAMES } from '../../lib/services/devices';
import type { HubStore } from '../../lib/services/hub.svelte';
import type { ActivityStep, Device, DeviceCommand } from '../../lib/services/types';
import { canConfirm } from '../devices/devices';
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

/** The command classes of docs/API.md 3.5 a second send does no harm to. */
const SAFE_CLASSES = ['power_on', 'power_off', 'input', 'wake'];
const CLASSES = [...SAFE_CLASSES, 'power_toggle', 'toggle', 'step', 'action'];
/** The names that are a `toggle` or a `step` without a class of their own (ha_command.h). */
const NOT_TWICE =
  /^(mute|playpause|record|(volume|channel)(up|down)|direction(up|down|left|right)|fastforward|rewind)$/i;

/**
 * Whether `retry` sends a device's command again after a failure (orchestrator_queue.c,
 * `retry_rule`): always, only when the device's state shows that a power toggle did nothing, or
 * never, as for a volume key.
 */
export type Resend = 'always' | 'state' | 'never';

function resendOf(device: Device, command: DeviceCommand, powerSteps = false): Resend {
  // The Hub sends these steps to the device itself, whatever device they name.
  const [powerOn, powerOff] = [device.powerOnSequence, device.powerOffSequence].map((stored) =>
    readSequence(stored).map((step) => ({ ...step, deviceId: device.id })),
  );
  const classOf = (of: DeviceCommand): string => {
    if (of.class !== undefined && CLASSES.includes(of.class)) return of.class;
    const name = of.name.toLowerCase();
    const inBoth = [powerOn, powerOff].every((steps) =>
      steps.some((step) => stepUsesCommand(step, device.id, [name])),
    );
    if (POWER_NAMES.toggle.includes(name) || (inBoth && device.type !== 'HomeAssistant')) {
      return 'power_toggle';
    }
    if (POWER_NAMES.on.includes(name)) return 'power_on';
    if (POWER_NAMES.off.includes(name)) return 'power_off';
    if (/^input./.test(name)) return 'input';
    return NOT_TWICE.test(name) ? 'step' : 'action';
  };

  const own = classOf(command);
  if (isMacro(command)) {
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
    return (device.stateSource ?? 'assumed') === 'assumed' ? 'never' : 'state';
  }
  if (SAFE_CLASSES.includes(own)) return 'always';
  if (own !== 'action' || command.class === 'action') return 'never';
  const name = command.name.toLowerCase();
  if (device.inputs?.some((input) => input.command.toLowerCase() === name)) return 'always';
  // A key such as Home is what wakes the device when its turn-on steps have no power command.
  const wakes =
    powerOn.some((step) => stepUsesCommand(step, device.id, [name])) &&
    !powerOn.some((step) => {
      const sent = stepCommand(step, device);
      return sent !== undefined && ['power_on', 'power_toggle'].includes(classOf(sent));
    });
  return wakes ? 'always' : 'never';
}

/** `powerSteps`: the step is one of the device's own turn-on or turn-off steps. */
export function resend(step: ActivityStep, device: Device | undefined, powerSteps = false): Resend {
  const command = stepCommand(step, device);
  return device && command ? resendOf(device, command, powerSteps) : 'never';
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
  if (step.complete === 'verified') rules.push('verified');
  if (step.on_fail === 'retry' && resend(step, device, powerSteps) !== 'never') rules.push('retry');
  if (step.on_fail === 'ask') rules.push('ask');
  if (step.on_fail === 'abort') rules.push('abort');
  return rules;
}

/** "Waits for confirmation · Stops if it fails" */
export function rulesText(rules: readonly StepRule[]): string {
  return rules.map((rule) => t(RULE_TEXTS[rule])).join(' · ');
}
