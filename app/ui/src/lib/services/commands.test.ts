import { describe, expect, it, vi } from 'vitest';
import {
  commandStep,
  deleteCommand,
  macroTargets,
  saveCommand,
  batchPieces,
  CommandsPartlySaved,
  saveCommands,
  saveMacro,
  type MacroDraft,
} from './commands';
import { HubError, type HubHttpClient } from './http';

function hub(reply: unknown = { ok: true }) {
  const post = vi.fn(async () => reply);
  return { post, http: { post } as unknown as Pick<HubHttpClient, 'post'> };
}

const draft = (fields: Partial<MacroDraft> = {}): MacroDraft => ({
  name: 'TheaterMode',
  oldName: '',
  commandId: '',
  commandClass: 'auto',
  steps: [],
  ...fields,
});

describe('macroTargets', () => {
  it('leaves out sequences and Bluetooth scripts, which a sequence cannot hold', () => {
    const power = { name: 'PowerOn', transport: 'ir' };
    const home = { name: 'Home', transport: 'bt' };

    expect(
      macroTargets([
        power,
        { name: 'Movie', transport: 'macro' },
        { name: 'Pair', keyCode: 'BT:SCRIPT:x', isMacro: true },
        home,
      ]),
    ).toEqual([power, home]);
  });
});

describe('saveCommand', () => {
  it('saves a new command with the fields given and gives its id', async () => {
    const { post, http } = hub({ ok: true, commandId: 'c_7' });

    const id = await saveCommand(http, '10', {
      name: 'Input HDMI 2',
      raw: 'G:NEC1:(1)()():3',
      transport: 'ir',
    });

    expect(id).toBe('c_7');
    expect(post).toHaveBeenCalledWith('/api/command-save', {
      deviceId: '10',
      name: 'Input HDMI 2',
      raw: 'G:NEC1:(1)()():3',
      transport: 'ir',
    });
  });

  it('lets the fields win over the saved command’s slot', async () => {
    const { post, http } = hub({ ok: true });

    await saveCommand(
      http,
      '10',
      { name: 'Up', raw: 'PLUGIN:alpha:up', plugin: 'alpha' },
      { id: 'p_1', name: 'Up', transport: 'plugin', plugin: 'beta' },
    );

    expect(post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({ raw: 'PLUGIN:alpha:up', plugin: 'alpha', commandId: 'p_1' }),
    );
  });

  it('renames a saved command picked by its slot and keeps its id', async () => {
    const { post, http } = hub({ ok: true });

    const id = await saveCommand(
      http,
      '10',
      { name: 'Home screen', commandClass: 'repeatable' },
      { id: 'c_2', name: 'Home', transport: 'bt', plugin: '' },
    );

    expect(id).toBe('c_2');
    expect(post).toHaveBeenCalledWith('/api/command-save', {
      deviceId: '10',
      name: 'Home screen',
      commandClass: 'repeatable',
      oldName: 'Home',
      commandId: 'c_2',
      transport: 'bt',
    });
  });

  it('fails when the Hub stored nothing', async () => {
    const { http } = hub({ ok: false });

    await expect(saveCommand(http, '99', { name: 'Home' })).rejects.toBeInstanceOf(HubError);
  });
});

describe('saveCommands', () => {
  it('adds commands in one write and gives how many the Hub stored', async () => {
    const { post, http } = hub({ ok: true, count: 2 });
    const commands = [
      { name: 'Home', raw: 'PLUGIN:tv:home' },
      { name: 'Volume', raw: 'PLUGIN:tv:vol', range: [0, 100] },
    ];
    await expect(saveCommands(http, '10', commands)).resolves.toBe(2);
    expect(post).toHaveBeenCalledWith('/api/commands-batch', { deviceId: '10', commands });
  });

  it('fails when the Hub stored nothing for want of the device', async () => {
    const { http } = hub({ ok: false, count: 0 });
    await expect(saveCommands(http, '10', [{ name: 'A', raw: 'x' }])).rejects.toThrow(
      'did not store',
    );
  });

  it('cuts a batch in pieces the Hub takes, in order; a larger command alone', () => {
    const command = (name: string, size: number) => ({ name, raw: 'x'.repeat(size) });
    // {"name":"A","raw":""} is 21 bytes, and each takes a comma: 78 more make 100.
    const [a, b, c] = [command('A', 78), command('B', 78), command('C', 178)];
    expect(batchPieces([a, b, c], 200)).toEqual([[a, b], [c]]);
    expect(batchPieces([a, b, c], 199)).toEqual([[a], [b], [c]]);
    expect(batchPieces([c, a], 100)).toEqual([[c], [a]]);
    expect(batchPieces([])).toEqual([]);
    // Bytes, not characters: é takes two.
    expect(batchPieces([command('é', 77), command('B', 78)], 200)).toHaveLength(1);
    expect(batchPieces([command('é', 78), command('B', 78)], 200)).toHaveLength(2);
  });

  it('sends a large batch in pieces under 64 KiB and adds up what each stored', async () => {
    const post = vi.fn(async (_path: string, body: { commands: unknown[] }) => ({
      ok: true,
      count: body.commands.length,
    }));
    const http = { post } as unknown as Pick<HubHttpClient, 'post'>;
    const commands = Array.from({ length: 120 }, (_, n) => ({
      name: `C${n}`,
      raw: `0000 006D ${'0016 0041 '.repeat(100)}`,
    }));
    await expect(saveCommands(http, '10', commands)).resolves.toBe(120);
    expect(post).toHaveBeenCalledTimes(3);
    for (const [, body] of post.mock.calls) {
      expect(new TextEncoder().encode(JSON.stringify(body)).length).toBeLessThanOrEqual(65536);
    }
  });

  it('says how many were stored when a later piece fails', async () => {
    const { post, http } = hub({ ok: true, count: 1 });
    const refused = new HubError('http', 'Request body too large', { status: 413 });
    post.mockResolvedValueOnce({ ok: true, count: 1 }).mockRejectedValueOnce(refused);
    const big = (name: string) => ({ name, raw: 'x'.repeat(40_000) });

    const failure = await saveCommands(http, '10', [big('A'), big('B')]).catch((error) => error);
    expect(failure).toBeInstanceOf(CommandsPartlySaved);
    expect(failure).toMatchObject({ stored: 1, cause: refused });

    post.mockRejectedValueOnce(refused);
    await expect(saveCommands(http, '10', [big('A'), big('B')])).rejects.toBe(refused);
  });
});

describe('saveMacro', () => {
  it('saves a new sequence with its steps in the Hub limits and gives its new id', async () => {
    const { post, http } = hub({ ok: true, commandId: 'c_99' });
    const step = commandStep({ id: 'c_1', name: 'PowerOn', transport: 'ir' });

    const id = await saveMacro(
      http,
      '10',
      draft({
        steps: [
          { ...step, hold: 20000 },
          { type: 'delay', delay: 0 },
          { type: 'delay', delay: 999999 },
          { ...step, hold: 0 },
        ],
      }),
    );

    expect(id).toBe('c_99');
    expect(post).toHaveBeenCalledWith('/api/command-save', {
      deviceId: '10',
      name: 'TheaterMode',
      transport: 'macro',
      commandClass: 'auto',
      macroSteps: [
        { type: 'command', command: 'PowerOn', commandId: 'c_1', transport: 'ir', hold: 10000 },
        // An empty wait gets the default; a long one stops at two minutes.
        { type: 'delay', delay: 500 },
        { type: 'delay', delay: 120000 },
        { type: 'command', command: 'PowerOn', commandId: 'c_1', transport: 'ir' },
      ],
    });
  });

  it('renames a saved sequence by its id and keeps that id', async () => {
    const { post, http } = hub({ ok: true });

    const id = await saveMacro(
      http,
      '10',
      draft({ name: 'Cinema', oldName: 'TheaterMode', commandId: 'c_5' }),
    );

    expect(id).toBe('c_5');
    expect(post).toHaveBeenCalledWith(
      '/api/command-save',
      expect.objectContaining({ name: 'Cinema', oldName: 'TheaterMode', commandId: 'c_5' }),
    );
  });
});

describe('deleteCommand', () => {
  it('deletes the command picked by its name and its slot', async () => {
    const { post, http } = hub();

    await deleteCommand(http, '10', { id: 'c_5', name: 'TheaterMode', transport: 'macro' });

    expect(post).toHaveBeenCalledWith('/api/command-delete', {
      deviceId: '10',
      command: 'TheaterMode',
      commandId: 'c_5',
      transport: 'macro',
    });
  });

  it('fails when the Hub had no such command', async () => {
    const { http } = hub({ ok: false });

    await expect(deleteCommand(http, '10', { name: 'Gone' })).rejects.toThrow(
      'The Hub has no such command',
    );
  });
});
