import { afterEach, describe, expect, it, vi } from 'vitest';
import type { Device } from '../../../lib/services/types';
import { btAckFixture, btRefusedFixture, btSocket } from '../../../test/fixtures/btAck';
import { BtMacroRun, btScriptOf, parseBtScript, savedMacros } from './bt-macro.svelte';

describe('parseBtScript', () => {
  it('reads TEXT, KEY and WAIT, any case, skipping blank lines and comments', () => {
    expect(
      parseBtScript('# open the search\nKEY ctrl+f\n\n  text  hello world \nwait 250'),
    ).toEqual([
      { op: 'key', key: 'ctrl+f' },
      { op: 'text', text: 'hello world' },
      { op: 'wait', ms: 250 },
    ]);
  });

  it.each([
    ['a line that is no step', 'KEY enter\nPRESS a', { reason: 'syntax', line: 2 }],
    ['a step without its argument', 'TEXT', { reason: 'syntax', line: 1 }],
    ['a wait that is not a whole number', 'WAIT 1.5', { reason: 'wait', line: 1 }],
    ['a negative wait', 'WAIT -5', { reason: 'wait', line: 1 }],
    ['a wait over 10 s', '\nWAIT 10001', { reason: 'wait', line: 2 }],
    ['a key name over 64 characters', `KEY ${'a'.repeat(65)}`, { reason: 'key', line: 1 }],
    ['a text over 240 bytes', `TEXT ${'é'.repeat(121)}`, { reason: 'text', line: 1 }],
    [
      'a text the Hub cannot type',
      'KEY enter\nTEXT café (to go)',
      { reason: 'chars', line: 2, chars: ['é', '(', ')'] },
    ],
    ['no step at all', '# nothing\n\n', { reason: 'empty' }],
  ])('refuses %s', (_name, script, error) => {
    expect(parseBtScript(script)).toEqual(error);
  });

  it('takes the limits themselves', () => {
    expect(parseBtScript(`WAIT 10000\nWAIT 0\nTEXT ${'a'.repeat(240)}`)).toHaveLength(3);
  });
});

describe('saved macros', () => {
  const tv: Device = {
    id: '7',
    name: 'Shield',
    type: 'BT',
    commands: [
      'Home',
      { name: 'Search', raw: 'BT:SCRIPT:KEY ctrl+f\nTEXT news', isMacro: true },
      { name: 'Select', keyCode: 'HID:0x28' },
      { name: 'Login', keyCode: 'BT:SCRIPT:TEXT me' },
    ],
  };

  it('reads the script of a saved macro, from its code', () => {
    expect(btScriptOf({ name: 'Search', raw: 'BT:SCRIPT:KEY enter' })).toBe('KEY enter');
    expect(btScriptOf({ name: 'Select', keyCode: 'HID:0x28' })).toBeUndefined();
    expect(btScriptOf({ name: 'Sequence', transport: 'macro', isMacro: true })).toBeUndefined();
  });

  it('lists the devices that have some, with them', () => {
    const other: Device = { id: '8', name: 'TV', type: 'IR', commands: [{ name: 'Power' }] };
    expect(savedMacros([other, tv])).toEqual([
      {
        device: tv,
        macros: [
          { command: tv.commands[1], script: 'KEY ctrl+f\nTEXT news' },
          { command: tv.commands[3], script: 'TEXT me' },
        ],
      },
    ]);
  });
});

describe('BtMacroRun', () => {
  afterEach(() => {
    vi.useRealTimers();
  });

  const steps = [
    { op: 'key', key: 'home' },
    { op: 'wait', ms: 1000 },
    { op: 'text', text: 'news' },
  ] as const;

  it('sends the steps in order on the host, with the gap between them', async () => {
    vi.useFakeTimers();
    const ws = btSocket();
    const run = new BtMacroRun(ws);

    const done = run.start(steps, 50, 'AA:BB:CC:DD:EE:01');
    await vi.advanceTimersByTimeAsync(0);
    expect(ws.sendAction).toHaveBeenCalledTimes(1);
    expect(run.running).toBe(true);
    await vi.advanceTimersByTimeAsync(50 + 1000 + 49);
    expect(ws.sendAction).toHaveBeenCalledTimes(1);
    expect(run.step).toBe(2);
    await vi.advanceTimersByTimeAsync(1);
    await done;

    expect(ws.sendAction.mock.calls).toEqual([
      ['bt_key', { key: 'home', keyAction: 'tap', target: 'AA:BB:CC:DD:EE:01' }],
      ['bt_text', { text: 'news', target: 'AA:BB:CC:DD:EE:01' }],
    ]);
    expect(run).toMatchObject({ running: false, step: 3, total: 3, outcome: { kind: 'done' } });
  });

  it('stops at once, in a wait, and sends nothing more', async () => {
    vi.useFakeTimers();
    const ws = btSocket();
    const run = new BtMacroRun(ws);

    const done = run.start(steps, 0);
    await vi.advanceTimersByTimeAsync(500);
    run.stop();
    await done;
    await vi.advanceTimersByTimeAsync(5000);

    expect(ws.sendAction).toHaveBeenCalledTimes(1);
    expect(run).toMatchObject({ running: false, outcome: { kind: 'stopped' } });
  });

  it('sends nothing more after a stop while a step is on its way', async () => {
    let answer: () => void = () => undefined;
    const ws = btSocket(
      (action) => new Promise((resolve) => (answer = () => resolve(btAckFixture(action)))),
    );
    const run = new BtMacroRun(ws);

    const done = run.start([steps[0], steps[2]], 0);
    run.stop();
    answer();
    await done;

    expect(ws.sendAction).toHaveBeenCalledTimes(1);
    expect(run.outcome).toEqual({ kind: 'stopped' });
  });

  it('ends at a step the Hub refuses, and says which', async () => {
    const ws = btSocket(async (action) => btRefusedFixture(action));
    const run = new BtMacroRun(ws);

    await run.start([steps[0], steps[2]], 0);

    expect(ws.sendAction).toHaveBeenCalledTimes(1);
    expect(run.outcome).toEqual({
      kind: 'failed',
      step: 1,
      error: 'Bluetooth stack not running',
    });
  });

  it('a new run ends the one under way', async () => {
    vi.useFakeTimers();
    const ws = btSocket();
    const run = new BtMacroRun(ws);

    const first = run.start(steps, 0);
    await vi.advanceTimersByTimeAsync(100);
    const second = run.start([{ op: 'key', key: 'back' }], 0);
    await vi.advanceTimersByTimeAsync(5000);
    await Promise.all([first, second]);

    expect(ws.sendAction.mock.calls.map(([, payload]) => payload.key)).toEqual(['home', 'back']);
    expect(run.outcome).toEqual({ kind: 'done' });
  });
});
