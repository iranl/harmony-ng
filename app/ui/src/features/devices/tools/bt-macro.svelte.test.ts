import { afterEach, describe, expect, it, vi } from 'vitest';
import type { Device } from '../../../lib/services/types';
import { sendBtText } from '../../../lib/services/bluetooth';
import { HubWsError } from '../../../lib/services/wsRequests';
import { btAckFixture, btRefusedFixture, btSocket } from '../../../test/fixtures/btAck';
import { btStatusFixture } from '../../../test/fixtures/btStatus';
import {
  BtMacroRun,
  btScriptErrorMessage,
  btScriptOf,
  btScriptOfCode,
  macroBlocked,
  macroBlockedMessage,
  macroOutcomeMessage,
  parseBtScript,
  savedMacros,
} from './bt-macro.svelte';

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
    ['a control character in a key name', 'KEY ctrl+\tc', { reason: 'key', line: 1 }],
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

  it('says what is wrong, on which line', () => {
    expect(btScriptErrorMessage({ reason: 'empty' })).toBe('The script has no step.');
    expect(btScriptErrorMessage({ reason: 'wait', line: 3 })).toBe(
      'Line 3: WAIT takes 0 to 10000 milliseconds.',
    );
    expect(btScriptErrorMessage({ reason: 'chars', line: 2, chars: ['é', '('] })).toBe(
      'Line 2: the Hub cannot type these characters: é (',
    );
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

  it('reads the script of a code, only after the whole prefix', () => {
    expect(btScriptOfCode('BT:SCRIPT:TEXT me')).toBe('TEXT me');
    expect(btScriptOfCode('BT:SCRIPT:')).toBe('');
    expect(btScriptOfCode('bt:script:TEXT me')).toBeUndefined();
    expect(btScriptOfCode('HID:0C:0221')).toBeUndefined();
  });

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

describe('macroBlocked', () => {
  const tv = 'AA:BB:CC:DD:EE:01';
  const player = 'AA:BB:CC:DD:EE:FF';
  const connected = btStatusFixture.hosts.map((each) => ({ ...each, connected: true }));

  it('refuses a macro with keys or text for a host that is not connected', () => {
    expect(macroBlocked([{ op: 'key', key: 'home' }], btStatusFixture, tv)).toBe('not_connected');
    expect(macroBlocked([{ op: 'text', text: 'hi' }], btStatusFixture, tv)).toBe('not_connected');
    expect(macroBlocked([{ op: 'wait', ms: 10 }], btStatusFixture, tv)).toBeNull();
  });

  it('refuses a text for a host without the keyboard page, not its keys', () => {
    const status = { ...btStatusFixture, hosts: connected };
    expect(macroBlocked([{ op: 'text', text: 'hi' }], status, tv)).toBe('no_keyboard');
    expect(macroBlocked([{ op: 'key', key: 'vol_up' }], status, tv)).toBeNull();
    expect(macroBlocked([{ op: 'text', text: 'hi' }], status, player)).toBeNull();
  });

  it('refuses a text a PS3 host would not type whole: one with more than digits', () => {
    const ps3 = connected.map((each) => ({ ...each, profile: 'ps3', pages: [] }));
    const status = { ...btStatusFixture, hosts: ps3 };
    expect(macroBlocked([{ op: 'text', text: '1234' }], status, player)).toBeNull();
    expect(macroBlocked([{ op: 'text', text: '12a' }], status, player)).toBe('ps3');
    expect(macroBlocked([{ op: 'key', key: 'up' }], status, player)).toBeNull();
  });

  it('says no host is paired rather than not connected when the Hub has none', () => {
    const none = { ...btStatusFixture, host: null, hosts: [] };
    expect(macroBlocked([{ op: 'key', key: 'home' }], none, tv)).toBe('no_host');
    expect(macroBlocked([{ op: 'key', key: 'home' }], none, undefined)).toBe('no_host');
    expect(macroBlocked([{ op: 'wait', ms: 10 }], none, tv)).toBeNull();
  });

  it('lets a macro run before the Hub sent its status', () => {
    expect(macroBlocked([{ op: 'text', text: 'hi' }], null, tv)).toBeNull();
  });

  it('says why, with the host’s name', () => {
    expect(macroBlockedMessage('no_keyboard', 'Shield')).toBe(
      "Shield has no keyboard page: the Hub would type none of the macro's text.",
    );
    expect(macroBlockedMessage('no_host', 'Shield')).toBe(
      'No paired host: pair one in Settings, Bluetooth, to type on it.',
    );
  });
});

describe('macroOutcomeMessage', () => {
  it.each([
    [{ kind: 'done' }, 'Macro finished'],
    [{ kind: 'stopped' }, 'Macro stopped'],
    [{ kind: 'failed', step: 2, error: 'Timeout' }, 'Step 2 not sent: Timeout'],
    [{ kind: 'unsure', step: 1, error: 'Closed' }, 'Step 1 may have been sent: Closed'],
    [
      { kind: 'blocked', step: 3, reason: 'ps3' },
      "Step 3 not sent: Shield is a PlayStation 3: the Hub would type only the digits of the macro's text.",
    ],
  ] as const)('says how a run ended: %o', (outcome, said) => {
    expect(macroOutcomeMessage(outcome, 'Shield')).toBe(said);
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
    // The text is typed by the Hub before the run ends: 30 ms a character, with a margin.
    await vi.advanceTimersByTimeAsync(4 * 30);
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

  it('sends a key after a text only once the Hub typed the text', async () => {
    vi.useFakeTimers();
    const ws = btSocket();
    const run = new BtMacroRun(ws);

    const done = run.start(
      [
        { op: 'text', text: 'hello' },
        { op: 'key', key: 'enter' },
      ],
      0,
    );
    await vi.advanceTimersByTimeAsync(5 * 30 - 1);
    expect(ws.sendAction).toHaveBeenCalledTimes(1);
    await vi.advanceTimersByTimeAsync(1);
    await done;

    expect(ws.sendAction.mock.calls.map(([action]) => action)).toEqual(['bt_text', 'bt_key']);
  });

  it('waits for a stopped run’s text to be typed before the next run’s first key', async () => {
    vi.useFakeTimers();
    const ws = btSocket();
    const run = new BtMacroRun(ws);

    void run.start([{ op: 'text', text: 'abcdefghij' }], 0);
    await vi.advanceTimersByTimeAsync(90);
    run.stop();
    const second = run.start([{ op: 'key', key: 'enter' }], 0);
    // The Hub types the ten characters until 300 ms.
    await vi.advanceTimersByTimeAsync(209);
    expect(ws.sendAction).toHaveBeenCalledTimes(1);
    await vi.advanceTimersByTimeAsync(1);
    await second;

    expect(ws.sendAction.mock.calls.map(([action]) => action)).toEqual(['bt_text', 'bt_key']);
  });

  it('shows no step while it waits for a stopped run’s text, and none of the old run', async () => {
    vi.useFakeTimers();
    const ws = btSocket();
    const run = new BtMacroRun(ws);

    void run.start(
      [
        { op: 'key', key: 'a' },
        { op: 'text', text: 'abcdefghij' },
      ],
      0,
    );
    await vi.advanceTimersByTimeAsync(90);
    run.stop();
    const second = run.start([{ op: 'key', key: 'enter' }], 0);

    expect(run).toMatchObject({ running: true, step: 0, total: 1 });
    await vi.advanceTimersByTimeAsync(300);
    await second;
    expect(run).toMatchObject({ step: 1, outcome: { kind: 'done' } });
  });

  it('ends on the step a host that went away during the run can no longer take', async () => {
    vi.useFakeTimers();
    const host = 'AA:BB:CC:DD:EE:FF';
    const connected = (on: boolean) => ({
      ...btStatusFixture,
      hosts: btStatusFixture.hosts.map((each) => ({ ...each, connected: on })),
    });
    const ws = btSocket(undefined, connected(true));
    const run = new BtMacroRun(ws);

    const done = run.start(steps, 0, host);
    await vi.advanceTimersByTimeAsync(0);
    ws.btStatus = connected(false);
    await vi.advanceTimersByTimeAsync(1000);
    await done;

    // The Hub would ack the text for a host that is gone: the run says so, and sends nothing.
    expect(ws.sendAction.mock.calls.map(([action]) => action)).toEqual(['bt_key']);
    expect(run).toMatchObject({
      running: false,
      outcome: { kind: 'blocked', step: 3, reason: 'not_connected' },
    });
  });

  it('waits for a text sent from elsewhere, such as the keyboard’s text field', async () => {
    vi.useFakeTimers();
    const ws = btSocket();
    const run = new BtMacroRun(ws);

    await sendBtText(ws, 'hello');
    const done = run.start([{ op: 'key', key: 'enter' }], 0);
    await vi.advanceTimersByTimeAsync(5 * 30 - 1);
    expect(ws.sendAction).toHaveBeenCalledTimes(1);
    await vi.advanceTimersByTimeAsync(1);
    await done;

    expect(ws.sendAction.mock.calls.map(([action]) => action)).toEqual(['bt_text', 'bt_key']);
  });

  it('waits again for a text sent while it waits', async () => {
    vi.useFakeTimers();
    const ws = btSocket();
    const run = new BtMacroRun(ws);

    await sendBtText(ws, 'hello');
    const done = run.start([{ op: 'key', key: 'enter' }], 0);
    await vi.advanceTimersByTimeAsync(50);
    await sendBtText(ws, 'abc');
    // "abc" is typed after "hello": until 150 + 3 × 30 ms.
    await vi.advanceTimersByTimeAsync(240 - 50 - 1);
    expect(ws.sendAction).toHaveBeenCalledTimes(2);
    await vi.advanceTimersByTimeAsync(1);
    await done;

    expect(ws.sendAction.mock.calls.map(([action]) => action)).toEqual([
      'bt_text',
      'bt_text',
      'bt_key',
    ]);
  });

  it('waits for a text the Hub has not answered yet', async () => {
    vi.useFakeTimers();
    const ws = btSocket(
      (action) => new Promise((resolve) => setTimeout(() => resolve(btAckFixture(action)), 40)),
    );
    const run = new BtMacroRun(ws);

    void sendBtText(ws, 'hello');
    const done = run.start([{ op: 'key', key: 'enter' }], 0);
    await vi.advanceTimersByTimeAsync(5 * 30 - 1);
    expect(ws.sendAction).toHaveBeenCalledTimes(1);
    await vi.advanceTimersByTimeAsync(1 + 40);
    await done;

    expect(ws.sendAction.mock.calls.map(([action]) => action)).toEqual(['bt_text', 'bt_key']);
  });

  it('does not let a stopped run’s wait end the next run’s wait early', async () => {
    vi.useFakeTimers();
    const ws = btSocket();
    const run = new BtMacroRun(ws);
    const keys = () => ws.sendAction.mock.calls.map(([, payload]) => payload.key);

    void run.start(
      [
        { op: 'wait', ms: 1000 },
        { op: 'key', key: 'a' },
      ],
      0,
    );
    await vi.advanceTimersByTimeAsync(500);
    const second = run.start(
      [
        { op: 'wait', ms: 1000 },
        { op: 'key', key: 'b' },
      ],
      0,
    );
    // The first wait would have ended now.
    await vi.advanceTimersByTimeAsync(600);
    expect(keys()).toEqual([]);
    await vi.advanceTimersByTimeAsync(400);
    await second;

    expect(keys()).toEqual(['b']);
  });

  it('ends the next run although the stopped one’s step answered during it', async () => {
    vi.useFakeTimers();
    let answer: () => void = () => undefined;
    const ws = btSocket((action) =>
      ws.sendAction.mock.calls.length === 1
        ? new Promise((resolve) => (answer = () => resolve(btAckFixture(action))))
        : Promise.resolve(btAckFixture(action)),
    );
    const run = new BtMacroRun(ws);
    const pair = (a: string, b: string) =>
      [
        { op: 'key', key: a },
        { op: 'key', key: b },
      ] as const;

    void run.start(pair('a', 'b'), 50);
    run.stop();
    const second = run.start(pair('x', 'y'), 50);
    await vi.advanceTimersByTimeAsync(0);
    answer();
    await vi.advanceTimersByTimeAsync(200);
    await second;

    expect(ws.sendAction.mock.calls.map(([, payload]) => payload.key)).toEqual(['a', 'x', 'y']);
    expect(run.outcome).toEqual({ kind: 'done' });
  });

  it('says a step may have gone out after a timeout', async () => {
    const ws = btSocket(() => Promise.reject(new HubWsError('timeout', 'No answer')));
    const run = new BtMacroRun(ws);

    await run.start([steps[0]], 0);

    expect(run.outcome).toEqual({ kind: 'unsure', step: 1, error: 'No answer' });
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
