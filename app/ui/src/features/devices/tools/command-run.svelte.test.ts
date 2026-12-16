import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { haCombinedFixture, haLightsFixture } from '../../../test/fixtures/haDevices';
import { HubError } from '../../../lib/services/http';
import type { Device } from '../../../lib/services/types';
import { inventoryFixture } from '../../../test/fixtures/inventory';
import { mockHubHttp } from '../../../test/mock-hub-http';
import { CommandRun, keyedCommands, runnableCommands } from './command-run.svelte';

const tv: Device = inventoryFixture.devices[0];
const commands = [{ name: 'PowerOn' }, { name: 'Input HDMI 1' }, { id: 'c_3', name: 'PowerOff' }];

function setup() {
  const http = mockHubHttp(
    async () => undefined,
    async (): Promise<unknown> => ({ ok: true }),
  );
  return { http, run: new CommandRun(http) };
}

const sentNames = (http: ReturnType<typeof setup>['http']) =>
  (http.post.mock.calls as unknown as [string, { command: string }][]).map(
    ([, body]) => body.command,
  );

beforeEach(() => vi.useFakeTimers());
afterEach(() => vi.useRealTimers());

describe('CommandRun', () => {
  it('sends the commands in order, the gap between them, and counts them', async () => {
    const { http, run } = setup();

    const done = run.start(tv, commands, 500);
    await vi.advanceTimersByTimeAsync(0);
    expect(sentNames(http)).toEqual(['PowerOn']);
    expect(run).toMatchObject({ running: true, done: 1, total: 3, current: 'Input HDMI 1' });

    await vi.advanceTimersByTimeAsync(499);
    expect(sentNames(http)).toEqual(['PowerOn']);
    await vi.advanceTimersByTimeAsync(1);
    expect(sentNames(http)).toEqual(['PowerOn', 'Input HDMI 1']);

    await vi.advanceTimersByTimeAsync(500);
    await done;
    expect(sentNames(http)).toEqual(['PowerOn', 'Input HDMI 1', 'PowerOff']);
    // Not a person's press, which the Hub may drop after saying yes; the id picks the command.
    expect(http.post).toHaveBeenLastCalledWith(
      '/api/ir-send',
      { deviceId: '2001', command: 'PowerOff', commandId: 'c_3' },
      { timeoutMs: 30000 },
    );
    expect(run).toMatchObject({ running: false, stopped: false, done: 3, failures: [] });
  });

  it('stops at once, in the middle of a gap', async () => {
    const { http, run } = setup();
    const done = run.start(tv, commands, 10000);
    await vi.advanceTimersByTimeAsync(0);

    run.stop();
    await done;

    expect(run).toMatchObject({ running: false, stopped: true, done: 1, total: 3 });
    await vi.advanceTimersByTimeAsync(20000);
    expect(sentNames(http)).toEqual(['PowerOn']);
  });

  it('notes a command the Hub refuses and goes on with the next one', async () => {
    const { http, run } = setup();
    http.post.mockRejectedValueOnce(new HubError('http', 'Unknown command', { status: 500 }));

    const done = run.start(tv, commands, 0);
    await vi.runAllTimersAsync();
    await done;

    expect(sentNames(http)).toEqual(['PowerOn', 'Input HDMI 1', 'PowerOff']);
    expect(run.failures).toEqual([{ command: 'PowerOn', error: 'Unknown command' }]);
    expect(run).toMatchObject({ done: 3, stopped: false });
  });

  it('stops when the session ends: every next command would be refused', async () => {
    const { http, run } = setup();
    http.post.mockRejectedValueOnce(new HubError('unauthorized', 'Sign in', { status: 401 }));

    await run.start(tv, commands, 0);

    expect(sentNames(http)).toEqual(['PowerOn']);
    expect(run).toMatchObject({ running: false, stopped: true, failures: [] });
  });

  it('stops when the Hub is out of reach, instead of waiting out each next command', async () => {
    const { http, run } = setup();
    http.post.mockRejectedValueOnce(new HubError('timeout', 'Hub unreachable'));

    await run.start(tv, commands, 0);

    expect(sentNames(http)).toEqual(['PowerOn']);
    expect(run).toMatchObject({ running: false, stopped: true, done: 1 });
    expect(run.failures).toEqual([{ command: 'PowerOn', error: 'Hub unreachable' }]);
  });

  it('keeps the gap within 0 to 10 s', async () => {
    const { http, run } = setup();
    void run.start(tv, commands.slice(0, 2), 60000);
    await vi.advanceTimersByTimeAsync(10000);

    expect(sentNames(http)).toEqual(['PowerOn', 'Input HDMI 1']);
  });

  it('drops the answer of a run that a new one replaced', async () => {
    const { http, run } = setup();
    let answer: () => void = () => undefined;
    http.post.mockImplementationOnce(() => new Promise((resolve) => (answer = () => resolve({}))));
    const first = run.start(tv, commands, 0);
    await vi.advanceTimersByTimeAsync(0);

    const second = run.start(tv, [{ name: 'PowerOff' }], 0);
    answer();
    await Promise.all([first, second]);

    expect(sentNames(http)).toEqual(['PowerOn', 'PowerOff']);
    expect(run).toMatchObject({ total: 1, done: 1, stopped: false });
  });
});

describe('runnableCommands', () => {
  it('leaves out the sequences, which only send the other commands again', () => {
    const device: Device = {
      ...tv,
      commands: ['Mute', { name: 'Movie', transport: 'macro', macroSteps: [] }, { name: 'Up' }],
    };

    expect(runnableCommands(device)).toEqual([{ name: 'Mute' }, { name: 'Up' }]);
  });

  it('leaves out the Home Assistant commands a tap cannot send without a value', () => {
    const names = (device: Device, devices: Device[] = []) =>
      runnableCommands(device, devices).map(({ name }) => name);
    expect(names(haLightsFixture)).toEqual(['PowerToggle', 'BrightnessUp']);
    expect(names(haCombinedFixture, [haLightsFixture])).toEqual(['PowerOn', 'Lights']);
  });
});

describe('keyedCommands', () => {
  it('keys a command by its id, else by its transport, name and rank among its namesakes', () => {
    const keys = keyedCommands([
      { name: 'Power', id: 7, transport: 'ir' },
      { name: 'Mute' },
      { name: 'Mute' },
      { name: 'Mute', transport: 'bt' },
    ]).map(({ key }) => key);

    expect(keys).toEqual(['id:7', 'name:/Mute#0', 'name:/Mute#1', 'name:bt/Mute#0']);
  });

  it('gives a command the same key when the others move', () => {
    const before = keyedCommands([{ name: 'Up' }, { name: 'Down' }]);
    const after = keyedCommands([{ name: 'Down' }, { name: 'Up' }]);

    expect(after.find(({ command }) => command.name === 'Up')?.key).toBe(before[0].key);
  });
});
