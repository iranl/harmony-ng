import { describe, expect, it, vi } from 'vitest';
import {
  cancelActivity,
  deleteActivity,
  fixActivityDevice,
  getActivities,
  getActivityHelp,
  isPowerOffEntry,
  powerOff,
  resendActivity,
  saveActivity,
  setSleepTimer,
  sleepTimerMinutesLeft,
  startActivity,
  testSequence,
  testSequenceTimeoutMs,
  type ActivitiesHttp,
} from './activities';

function fakeHttp() {
  return { get: vi.fn(async () => ({})), post: vi.fn(async () => ({})) };
}

describe('activity routes', () => {
  it('call the routes of docs/API.md 4 with their bodies', async () => {
    const http = fakeHttp();
    const client = http as unknown as ActivitiesHttp;

    await getActivities(client);
    await startActivity(client, '1001');
    await powerOff(client);
    await cancelActivity(client);
    await resendActivity(client, '1001');
    await getActivityHelp(client, '1001');
    await fixActivityDevice(client, '2001', 'input');
    await setSleepTimer(client, 30, '1001');

    expect(http.get.mock.calls).toEqual([
      ['/api/activities'],
      ['/api/activity/help?activity=1001'],
    ]);
    expect(http.post.mock.calls).toEqual([
      ['/api/activity-start', { activity: '1001' }],
      ['/api/activity-stop', {}],
      ['/api/activity-cancel', {}],
      ['/api/activity/help', { activity: '1001' }],
      ['/api/activity/help/fix', { device: '2001', fix: 'input' }],
      ['/api/sleep-timer', { minutes: 30, activity: '1001' }],
    ]);
  });
});

describe('isPowerOffEntry', () => {
  it('knows the PowerOff pseudo-activity by its id or its name', () => {
    expect(isPowerOffEntry({ id: '-1', name: 'Off' })).toBe(true);
    expect(isPowerOffEntry({ id: '-1.0', name: 'Off' })).toBe(true);
    expect(isPowerOffEntry({ id: '7', name: 'Power Off' })).toBe(true);
    expect(isPowerOffEntry({ id: '7', name: 'power_off' })).toBe(true);
    expect(isPowerOffEntry({ id: '1', name: 'Watch TV' })).toBe(false);
    expect(isPowerOffEntry({ id: '1', name: 'Power on the amp' })).toBe(false);
  });
});

describe('sleepTimerMinutesLeft', () => {
  it('counts down from when the Hub sent the time left, rounding up', () => {
    expect(sleepTimerMinutesLeft(1800, 0)).toBe(30);
    expect(sleepTimerMinutesLeft(1800, 1000)).toBe(30);
    expect(sleepTimerMinutesLeft(1800, 61_000)).toBe(29);
    expect(sleepTimerMinutesLeft(30, 0)).toBe(1);
    expect(sleepTimerMinutesLeft(30, 60_000)).toBe(1);
  });
});

describe('activity saves', () => {
  it('save and delete with the bodies of docs/API.md 4.6 and 4.7', async () => {
    const http = fakeHttp();
    http.post.mockResolvedValue({ ok: true });
    const client = http as unknown as ActivitiesHttp;
    const activity = { name: 'TV', deviceIds: ['3'], startSequence: [], stopSequence: [] };

    await saveActivity(client, activity);
    await deleteActivity(client, '7');

    expect(http.post.mock.calls).toEqual([
      ['/api/activity-save', activity],
      ['/api/activity-delete', { id: '7' }],
    ]);
  });

  it('takes the Hub’s 200 "ok": false for a failed delete', async () => {
    const http = fakeHttp();
    http.post.mockResolvedValue({ ok: false });

    await expect(deleteActivity(http as unknown as ActivitiesHttp, '8')).rejects.toMatchObject({
      name: 'HubError',
      kind: 'http',
    });
  });
});

describe('Test Live', () => {
  const steps = [
    { type: 'Command', deviceId: '3', command: 'PowerOn', hold: 2500 },
    { type: 'Delay', delay: 1500 },
  ];

  it('sends the steps of docs/API.md 4.8 and waits for every delay, gap and hold', async () => {
    const http = fakeHttp();
    http.post.mockResolvedValue({ ok: true, executed: 2 });

    await testSequence(http as unknown as ActivitiesHttp, steps);
    expect(http.post.mock.calls).toEqual([
      ['/api/activity-test-sequence', { steps }, { timeoutMs: 12000 + 10000 + 2500 + 1500 }],
    ]);
  });

  it('counts each delay, gap and hold as the Hub cuts them, and the whole test as it stops it', () => {
    expect(testSequenceTimeoutMs([])).toBe(12000);
    // A delay runs 3 s at most, a hold 10 s, and each command can wait a device's gap, 10 s at
    // most, before it is sent.
    expect(
      testSequenceTimeoutMs([
        { type: 'Delay', delay: 120000 },
        { type: 'Command', command: 'Up', hold: 20000 },
        { type: 'Delay', delay: -5 },
        { type: 'BTCommand', command: 'Up', hold: Number.NaN },
      ]),
    ).toBe(12000 + 3000 + (10000 + 10000) + 10000);
    // A command's own delay comes before its gap; a Switched step is only counted.
    expect(
      testSequenceTimeoutMs([
        { type: 'Command', command: 'PowerOn', delay: 500 },
        { type: 'Switched' },
        { type: 'activityswitched' },
      ]),
    ).toBe(12000 + 500 + 10000);
    // The Hub sends nothing after 300 s, but the step it started still ends: its delay and gap.
    const long = Array.from({ length: 64 }, () => ({ type: 'Command', hold: 10000, delay: 3000 }));
    expect(testSequenceTimeoutMs(long)).toBe(12000 + 300000 + 3000 + 10000);
  });
});
