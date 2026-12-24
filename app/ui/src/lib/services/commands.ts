import { commandSlot } from './devices';
import { HubError, type HubHttpClient } from './http';
import type { CommandClass, DeviceCommand, HttpHeader, MacroStep } from './types';

export type CommandsHttp = Pick<HubHttpClient, 'post'>;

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

/** What a save sets on a command (docs/API.md 3.5): a field left out keeps the stored value. */
export interface CommandFields {
  readonly name: string;
  /** Its code; left out, the Hub keeps the stored one. */
  readonly raw?: string;
  /** A Bluetooth script without its `BT:SCRIPT:`, in place of `raw`: the Hub marks it `isMacro`. */
  readonly script?: string;
  readonly repeats?: number;
  /** Its own IR port mask, 1 to 7; 0 sends it on the device's port. */
  readonly port?: number;
  readonly commandClass?: CommandClass;
  /** Optional icon name (stock or uploaded); null or "" removes it. */
  readonly icon?: string | null;
  /**
   * The transport, and plugin, of a new command of a combined device (3.10); the plugin also of a
   * saved one whose new code names a plugin, or that has no plugin field of its own.
   */
  readonly transport?: string;
  readonly plugin?: string;
  /** An HTTP command's request, or a TCP command's payload (3.9); such a command has no code. */
  readonly httpMethod?: string;
  readonly httpPath?: string;
  readonly httpBody?: string;
  readonly httpContentType?: string;
  readonly httpHeaders?: readonly HttpHeader[];
  readonly tcpPayload?: string;
  readonly tcpFormat?: 'text' | 'hex';
  /** A plugin command's value range and infrared alternative, from its manifest (3.5). */
  readonly range?: readonly number[];
  readonly irKeyCode?: string;
  readonly irWhen?: string;
}

/**
 * Posts a command save. The Hub answers `200 {"ok": false}` when it has no such device, which
 * stored nothing; resolves to the command's id, or `knownId` when the Hub gives none.
 */
async function postCommand(
  http: CommandsHttp,
  body: Record<string, unknown>,
  knownId = '',
): Promise<string> {
  const reply = await http.post<{ ok?: boolean; commandId?: string } | null>(
    '/api/command-save',
    body,
  );
  if (reply?.ok === false) {
    throw new HubError('http', 'The Hub did not store the command', { status: 200, data: reply });
  }
  return reply?.commandId ?? knownId;
}

/**
 * Saves a command and resolves to its id: a new one, or `saved` changed (and renamed), which its
 * present name and its slot pick among same-named commands.
 */
export function saveCommand(
  http: CommandsHttp,
  deviceId: string,
  fields: CommandFields,
  saved?: DeviceCommand,
): Promise<string> {
  return postCommand(
    http,
    // The fields win over the saved command's slot: a new code may name another plugin.
    {
      deviceId,
      ...(saved && commandSlot(saved)),
      ...fields,
      ...(saved && { oldName: saved.name }),
    },
    saved?.id === undefined ? '' : String(saved.id),
  );
}

/**
 * The most commands one batch request carries, in bytes of JSON: the Hub takes a body of at most
 * 64 KiB (http_server.c, `HTTP_BODY_MAX`) and answers 413 above; the rest of the body needs room
 * too (legacy `postBatchPieces`).
 */
export const BATCH_PIECE_BYTES = 60_000;

/** Commands in pieces of at most `limit` bytes of JSON, in order; a larger one goes alone. */
export function batchPieces<T>(commands: readonly T[], limit = BATCH_PIECE_BYTES): T[][] {
  const encoder = new TextEncoder();
  const pieces: T[][] = [];
  let size = 0;
  for (const command of commands) {
    const bytes = encoder.encode(JSON.stringify(command)).length + 1;
    const last = pieces.at(-1);
    if (last && size + bytes <= limit) {
      last.push(command);
      size += bytes;
    } else {
      pieces.push([command]);
      size = bytes;
    }
  }
  return pieces;
}

/**
 * The Hub refused a piece of a batch after storing the ones before: the first `stored` commands
 * are in. A screen may give it its own `message`, for the status line.
 */
export class CommandsPartlySaved extends Error {
  constructor(
    readonly stored: number,
    cause: unknown,
    message = `The Hub stored ${stored} commands, then refused the rest`,
  ) {
    super(message, { cause });
    this.name = 'CommandsPartlySaved';
  }
}

/**
 * Adds commands (docs/API.md 3.6) and resolves to how many the Hub stored; it skips an entry
 * without a name or a code. Each piece of {@link batchPieces} is one atomic write: when a later
 * one fails, {@link CommandsPartlySaved} says how many are in. `200 {"ok": false}`: no such
 * device, nothing stored by that piece.
 */
export async function saveCommands(
  http: CommandsHttp,
  deviceId: string,
  commands: readonly CommandFields[],
): Promise<number> {
  let stored = 0;
  for (const piece of batchPieces(commands)) {
    try {
      stored += await saveBatchPiece(http, deviceId, piece);
    } catch (failure) {
      if (stored === 0) throw failure;
      throw new CommandsPartlySaved(stored, failure);
    }
  }
  return stored;
}

async function saveBatchPiece(
  http: CommandsHttp,
  deviceId: string,
  commands: readonly CommandFields[],
): Promise<number> {
  const reply = await http.post<{ ok?: boolean; count?: number } | null>('/api/commands-batch', {
    deviceId,
    commands,
  });
  if (reply?.ok === false) {
    throw new HubError('http', 'The Hub did not store the commands', { status: 200, data: reply });
  }
  return reply?.count ?? 0;
}

/** Deletes a command, or a sequence, picked by its name and its slot (docs/API.md 3.7). */
export async function deleteCommand(
  http: CommandsHttp,
  deviceId: string,
  command: DeviceCommand,
): Promise<void> {
  const reply = await http.post<{ ok?: boolean } | null>('/api/command-delete', {
    deviceId,
    command: command.name,
    ...commandSlot(command),
  });
  // `200 {"ok": false}`: the device or the command is gone, nothing was deleted.
  if (reply?.ok === false) {
    throw new HubError('http', 'The Hub has no such command', { status: 200, data: reply });
  }
}

/** Saves a sequence, new or renamed, with its steps in the Hub's limits; resolves to its id. */
export function saveMacro(
  http: CommandsHttp,
  deviceId: string,
  macro: MacroDraft,
): Promise<string> {
  return postCommand(
    http,
    {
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
              ...(step.stopOnError && { stopOnError: true }),
            },
      ),
    },
    macro.commandId,
  );
}
