import { describe, expect, it, vi } from 'vitest';
import {
  commandStep,
  deleteMacro,
  macroTargets,
  saveCommandClass,
  saveMacro,
  type MacroDraft,
} from './commands';
import type { HubHttpClient } from './http';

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

describe('saveCommandClass', () => {
  it('saves the hold behaviour of the command picked by its slot', async () => {
    const { post, http } = hub();

    await saveCommandClass(
      http,
      '10',
      { id: 'c_2', name: 'Home', transport: 'bt', plugin: '' },
      'repeatable',
    );

    expect(post).toHaveBeenCalledWith('/api/command-save', {
      deviceId: '10',
      name: 'Home',
      commandId: 'c_2',
      transport: 'bt',
      commandClass: 'repeatable',
    });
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

describe('deleteMacro', () => {
  it('deletes the sequence by its name and id', async () => {
    const { post, http } = hub();

    await deleteMacro(http, '10', { oldName: 'TheaterMode', commandId: 'c_5' });

    expect(post).toHaveBeenCalledWith('/api/command-delete', {
      deviceId: '10',
      command: 'TheaterMode',
      commandId: 'c_5',
      transport: 'macro',
    });
  });
});
