import { commandSlot } from './devices';
import type { HubHttpClient } from './http';
import type { CommandClass, DeviceCommand, MacroStep } from './types';

type CommandsHttp = Pick<HubHttpClient, 'post'>;

/** A sequence of a device's commands and waits (docs/API.md 3.5, `transport: "macro"`). */
export interface MacroDraft {
  readonly name: string;
  /** The name it was saved under, for a rename; empty for a new sequence. */
  readonly oldName: string;
  /** Its stable id once saved. */
  readonly commandId: string;
  readonly commandClass: CommandClass;
  readonly steps: readonly MacroStep[];
}

/** The limits of docs/API.md 3.5: at most 32 steps, waits of 1 to 120000 ms, holds to 10000. */
export const MACRO_LIMITS = { steps: 32, delay: [1, 120000], hold: [0, 10000] } as const;

const clamp = (value: number, [min, max]: readonly [number, number]): number =>
  Math.max(min, Math.min(max, Math.round(value)));

/** A command, or a sequence, is one of the device's sequences: `transport: "macro"`. */
export function isMacro(command: DeviceCommand): boolean {
  return command.transport === 'macro';
}

/**
 * The commands a sequence may hold: the device's own, on any transport, never a sequence (the Hub
 * refuses those, docs/API.md 3.5) nor a Bluetooth script, which the Hub also marks `isMacro`.
 */
export function macroTargets(commands: readonly DeviceCommand[]): DeviceCommand[] {
  return commands.filter((command) => !isMacro(command) && command.isMacro !== true);
}

/** A step that sends `command`, picking it by its slot, with no hold. */
export function commandStep(command: DeviceCommand): MacroStep {
  return { type: 'command', command: command.name, ...commandSlot(command), hold: 0 };
}

/** Sets how a held key repeats the command (docs/API.md 3.5); `auto` removes the override. */
export function saveCommandClass(
  http: CommandsHttp,
  deviceId: string,
  command: DeviceCommand,
  commandClass: CommandClass,
): Promise<unknown> {
  return http.post('/api/command-save', {
    deviceId,
    name: command.name,
    ...commandSlot(command),
    commandClass,
  });
}

/** Saves a sequence, new or renamed, with its steps in the Hub's limits; resolves to its id. */
export async function saveMacro(
  http: CommandsHttp,
  deviceId: string,
  macro: MacroDraft,
): Promise<string> {
  const saved = await http.post<{ commandId?: string } | null>('/api/command-save', {
    deviceId,
    name: macro.name,
    ...(macro.oldName && { oldName: macro.oldName }),
    ...(macro.commandId && { commandId: macro.commandId }),
    transport: 'macro',
    commandClass: macro.commandClass,
    macroSteps: macro.steps.map((step) =>
      step.type === 'delay'
        ? { type: 'delay', delay: clamp(Number(step.delay) || 500, MACRO_LIMITS.delay) }
        : {
            type: 'command',
            command: step.command,
            ...(step.commandId && { commandId: step.commandId }),
            ...(step.transport && { transport: step.transport }),
            ...(step.plugin && { plugin: step.plugin }),
            ...(Number(step.hold) > 0 && { hold: clamp(Number(step.hold), MACRO_LIMITS.hold) }),
          },
    ),
  });
  return saved?.commandId ?? macro.commandId;
}

/** Deletes a saved sequence (docs/API.md 3.7). */
export function deleteMacro(
  http: CommandsHttp,
  deviceId: string,
  macro: Pick<MacroDraft, 'oldName' | 'commandId'>,
): Promise<unknown> {
  return http.post('/api/command-delete', {
    deviceId,
    command: macro.oldName,
    ...(macro.commandId && { commandId: macro.commandId }),
    transport: 'macro',
  });
}
