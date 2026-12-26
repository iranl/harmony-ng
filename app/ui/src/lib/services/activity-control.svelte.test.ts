import { flushSync } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { activitiesFixture } from '../../test/fixtures/activities';
import {
  activityHarness,
  activityState,
  completedFrame,
  stepFrame,
} from '../../test/harness/activity-hub.svelte';
import { HubError } from './http';
import type { ActivityStateCode } from './types';

const stops: (() => void)[] = [];

function setup(options?: Parameters<typeof activityHarness>[0]) {
  const harness = activityHarness(options);
  stops.push(harness.stop);
  return harness;
}

afterEach(() => {
  for (const stop of stops.splice(0)) stop();
});

describe('ActivityControl', () => {
  describe('the activity list', () => {
    it('reads the activities once connected, without the PowerOff entry', async () => {
      const { http, control } = setup();
      http.get.mockResolvedValueOnce({
        ...activitiesFixture,
        activities: [
          ...activitiesFixture.activities,
          { ...activitiesFixture.activities[0], id: '-1', name: 'PowerOff' },
        ],
      });

      await vi.waitFor(() => expect(control.activities).not.toBeNull());
      expect(control.activities!.map((activity) => activity.id)).toEqual(['1001', '1002']);
      expect(http.get).toHaveBeenCalledWith('/api/activities');
    });

    it('waits for the Hub, then reads it again when its activities change', async () => {
      const { http, control, push } = setup({ connected: false });
      flushSync();
      expect(http.get).not.toHaveBeenCalled();

      push({ connection: 'connected' });
      await vi.waitFor(() => expect(control.activities).toHaveLength(2));

      push({ configChanged: { type: 'config_changed', files: ['devices'] } });
      expect(http.get).toHaveBeenCalledOnce();
      push({ configChanged: { type: 'config_changed', files: ['activities'] } });
      expect(http.get).toHaveBeenCalledTimes(2);
    });

    it('reads a stale list again and marks it fresh', async () => {
      const { hub, http, push } = setup();
      await vi.waitFor(() => expect(http.get).toHaveBeenCalledOnce());

      push({ staleFiles: ['activities'] });
      await vi.waitFor(() => expect(hub.markFresh).toHaveBeenCalledWith(['activities']));
      expect(http.get).toHaveBeenCalledTimes(2);
      expect(hub.staleFiles).toEqual([]);
    });

    it('keeps why a read failed until a read succeeds', async () => {
      const { http, control } = setup();
      http.get.mockRejectedValueOnce(new HubError('http', 'Internal error', { status: 500 }));
      await vi.waitFor(() => expect(control.loadError).toBe('Internal error'));
      expect(control.activities).toBeNull();

      await control.load();
      expect(control.loadError).toBeNull();
      expect(control.activities).toHaveLength(2);
    });

    it('forgets the list of another Hub', async () => {
      const { control, push } = setup();
      await vi.waitFor(() => expect(control.activities).not.toBeNull());

      push({ snapshot: null, connection: 'connecting' });
      expect(control.activities).toBeNull();
    });

    it('forgets the error and the turned-off activity of another Hub', async () => {
      const { http, control, push } = setup({ state: activityState('1002', 3) });
      push({ activityProgress: stepFrame('-1', 1, 2, 'Amp PowerOff') });
      http.post.mockRejectedValueOnce(new Error('Interlock busy'));
      await control.startActivity('1001');
      expect(control.error).not.toBeNull();

      push({ snapshot: null, connection: 'connecting', activityState: null });
      expect(control.error).toBeNull();
      push({ activityProgress: completedFrame('-1', 1) });
      expect(control.failure?.activity).toBeNull();
    });
  });

  describe('the state', () => {
    it('is unknown while the Hub is out of reach, never off', () => {
      const { control, push } = setup();
      expect(control.phase).toBe('off');

      push({ connection: 'unreachable' });
      expect(control.phase).toBe('unknown');
      expect(control.currentId).toBeNull();
    });

    it('is unknown for a state code this app does not know', () => {
      const { control, push } = setup();
      push({
        activityState: { ...activityState('-1', 0), state: 4 as unknown as ActivityStateCode },
      });
      expect(control.phase).toBe('unknown');
    });

    it('names the running activity', async () => {
      const { control } = setup({ state: activityState('1002', 2) });
      await vi.waitFor(() => expect(control.running?.name).toBe('Listen to Music'));
      expect(control.currentId).toBe('1002');
    });
  });

  describe('a start', () => {
    it('shows its target at once, then follows the steps the Hub sends', async () => {
      const { http, control, push } = setup();
      const started = control.startActivity('1001');
      flushSync();

      expect(control.transitioning).toBe(true);
      expect(control.target).toBe('1001');
      await started;
      expect(http.post).toHaveBeenCalledWith('/api/activity-start', { activity: '1001' });

      push({ activityState: activityState('-1', 1) });
      push({ activityProgress: stepFrame('1001', 1, 2, 'TV PowerOn') });
      push({ activityProgress: stepFrame('1001', 2, 2, 'Activity switched') });
      expect(control.phase).toBe('starting');
      expect(control.steps.map((step) => step.desc)).toEqual(['TV PowerOn', 'Activity switched']);

      push({ activityState: activityState('1001', 2), activityProgress: null });
      push({ activityProgress: completedFrame('1001') });
      expect(control.transitioning).toBe(false);
      expect(control.target).toBeNull();
      expect(control.failure).toBeNull();
    });

    it('keeps showing a start the route answered until the Hub reports it', async () => {
      const { control, push } = setup();
      await control.startActivity('1001');
      flushSync();
      expect(control.transitioning).toBe(true);
      expect(control.target).toBe('1001');

      push({ activityState: activityState('-1', 1) });
      push({ activityState: activityState('1001', 2) });
      expect(control.transitioning).toBe(false);
    });

    it('ends a switch whose starting state was missed, from running to running', async () => {
      const { control, push } = setup({ state: activityState('1001', 2) });
      await control.startActivity('1002');
      flushSync();
      expect(control.transitioning).toBe(true);

      push({ activityState: activityState('1002', 2) });
      expect(control.transitioning).toBe(false);
    });

    it('takes the target from the Hub for a start made elsewhere', () => {
      const { control, push } = setup();
      push({ activityState: activityState('-1', 1) });
      expect(control.target).toBeNull();

      push({ activityProgress: stepFrame('1002', 1, 3, 'Amp PowerOn') });
      expect(control.target).toBe('1002');
    });

    it('is queued behind a running transition and shows as Next', async () => {
      const { http, control, push } = setup({ state: activityState('-1', 1) });
      push({ activityProgress: stepFrame('1001', 1, 3, 'TV PowerOn') });
      http.post.mockResolvedValueOnce({ success: true, state: 'queued' });

      await control.startActivity('1002');
      push({ activityState: activityState('-1', 1, '1002') });
      expect(control.target).toBe('1001');
      expect(control.queued).toBe('1002');
    });

    it('has the store follow the transition the Hub took, unless it queued it', async () => {
      const { http, hub, control } = setup();

      await control.startActivity('1001');
      expect(hub.expectTransition).toHaveBeenCalledTimes(1);
      await control.powerOff();
      expect(hub.expectTransition).toHaveBeenCalledTimes(2);

      http.post.mockResolvedValueOnce({ success: true, state: 'queued' });
      await control.startActivity('1002');
      http.post.mockRejectedValueOnce(new Error('refused'));
      await control.startActivity('1002');
      expect(hub.expectTransition).toHaveBeenCalledTimes(2);
    });

    it('follows a start the Hub took even when a newer click replaced its target', async () => {
      const { http, hub, control } = setup();
      let answer!: (value: { success: boolean; state: string }) => void;
      http.post.mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));

      const first = control.startActivity('1001');
      const second = control.startActivity('1002');
      await second;
      answer({ success: true, state: 'starting' });
      await first;

      expect(control.target).toBe('1002');
      expect(hub.expectTransition).toHaveBeenCalledTimes(2);
    });

    it('drops its target when the Hub queued it behind a transition started elsewhere', async () => {
      const { http, control, push } = setup();
      http.post.mockResolvedValueOnce({ success: true, state: 'queued' });

      await control.startActivity('1001');
      push({ activityState: activityState('-1', 1, '1001') });
      expect(control.target).toBeNull();
      expect(control.queued).toBe('1001');
    });

    it('reports a refused start with the Hub message and drops the target', async () => {
      const { http, control } = setup();
      http.post.mockRejectedValueOnce(
        new HubError('http', 'Could not build the transition', { status: 500 }),
      );

      await control.startActivity('1001');
      expect(control.error).toEqual({
        action: 'start',
        activity: '1001',
        message: 'Could not build the transition',
      });
      expect(control.transitioning).toBe(false);
    });

    it('cancels a start', async () => {
      const { http, control } = setup();
      void control.startActivity('1001');
      await control.cancel();

      expect(http.post).toHaveBeenCalledWith('/api/activity-cancel', {});
    });

    it('ends what it asked for when the Hub settles without a last frame (a cancel)', async () => {
      const { control, push } = setup();
      await control.startActivity('1001');
      push({ activityState: activityState('-1', 1) });
      expect(control.target).toBe('1001');

      push({ activityState: activityState('-1', 0) });
      push({ activityState: activityState('-1', 1) });
      expect(control.target).toBeNull();
    });
  });

  describe('failed steps', () => {
    it('lists the steps a start could not send, and a new transition clears them', () => {
      const { control, push } = setup({ state: activityState('-1', 1) });
      push({ activityProgress: stepFrame('1001', 1, 3, 'TV PowerOn') });
      push({ activityProgress: stepFrame('1001', 2, 3, 'Amp InputHdmi1', -6) });
      push({ activityProgress: stepFrame('1001', 3, 3, 'Box PowerOn', -1) });
      push({ activityState: activityState('1001', 2), activityProgress: null });
      push({ activityProgress: completedFrame('1001', 2) });

      expect(control.failure).toEqual({
        target: '1001',
        activity: '1001',
        count: 2,
        steps: [
          { step: 2, total: 3, desc: 'Amp InputHdmi1', failure: 'command' },
          { step: 3, total: 3, desc: 'Box PowerOn', failure: 'send' },
        ],
      });

      push({ activityState: activityState('1001', 3), activityProgress: null });
      push({ activityProgress: stepFrame('-1', 1, 1, 'TV PowerOff') });
      expect(control.failure).toBeNull();
      expect(control.steps).toHaveLength(1);
    });

    it('starts the steps again when a transition to the same target restarts', () => {
      const { control, push } = setup({ state: activityState('-1', 1) });
      push({ activityProgress: stepFrame('1001', 1, 3, 'TV PowerOn') });
      push({ activityProgress: stepFrame('1001', 2, 3, 'Amp PowerOn') });
      push({ activityProgress: stepFrame('1001', 1, 3, 'TV PowerOn') });

      expect(control.steps.map((step) => step.step)).toEqual([1]);
    });

    it('leaves the steps after the Switched marker out, also after the last frame', () => {
      const { control, push } = setup({ state: activityState('-1', 1) });
      push({ activityProgress: stepFrame('1001', 1, 2, 'TV PowerOn', -1) });
      push({ activityProgress: { ...stepFrame('1001', 3, 4, 'TV PowerOff'), tail: true } });
      push({ activityState: activityState('1001', 2), activityProgress: null });
      push({ activityProgress: completedFrame('1001', 1) });
      push({ activityProgress: { ...stepFrame('1001', 4, 4, 'Amp Input'), tail: true } });

      expect(control.steps.map((step) => step.step)).toEqual([1]);
      expect(control.failure).toMatchObject({ target: '1001', count: 1 });
      expect(control.failure).not.toHaveProperty('ended');
    });

    it('names the target of a start that a step ended', () => {
      const { control, push } = setup({ state: activityState('1002', 1) });
      push({ activityProgress: { ...stepFrame('1001', 1, 3, 'TV PowerOn'), result: 'waiting' } });
      push({ activityProgress: stepFrame('1001', 1, 3, 'TV PowerOn', -1) });
      push({ activityState: activityState('1002', 2), activityProgress: null });
      push({ activityProgress: { ...completedFrame('1002', 1), desc: 'Transition failed' } });

      expect(control.failure).toEqual({
        target: '1001',
        activity: '1001',
        count: 1,
        steps: [{ step: 1, total: 3, desc: 'TV PowerOn', failure: 'send' }],
        ended: true,
      });
      expect(control.currentId).toBe('1002');
      expect(control.transitioning).toBe(false);
    });

    it('takes a Help that a step ended as one to send again', () => {
      const { control, push } = setup({ state: activityState('1001', 1) });
      push({ activityProgress: stepFrame('1001', 1, 3, 'TV PowerOn', -1) });
      push({ activityState: activityState('1001', 2), activityProgress: null });
      push({ activityProgress: { ...completedFrame('1001', 1), desc: 'Transition failed' } });

      expect(control.failure).toMatchObject({ target: '1001', count: 1 });
      expect(control.failure).not.toHaveProperty('ended');
    });

    it('points a failed power off at the activity that was turned off', () => {
      const { control, push } = setup({ state: activityState('1002', 3) });
      push({ activityProgress: stepFrame('-1', 1, 1, 'Amp PowerOff', -5) });
      push({ activityState: activityState('-1', 0), activityProgress: null });
      push({ activityProgress: completedFrame('-1', 1) });

      expect(control.failure).toMatchObject({ target: '-1', activity: '1002', count: 1 });
      expect(control.failure!.steps[0].failure).toBe('device');
    });

    it('points a failed power off from off at no activity', () => {
      const { control, push } = setup({ state: activityState('-1', 3) });
      push({ activityProgress: stepFrame('-1', 1, 1, 'Amp PowerOff', -6) });
      push({ activityState: activityState('-1', 0), activityProgress: null });
      push({ activityProgress: completedFrame('-1', 1) });

      expect(control.failure).toMatchObject({ target: '-1', activity: null, count: 1 });
    });

    it('sends the start sequence again and says which toggles it left out', async () => {
      const { http, control, push } = setup({ state: activityState('-1', 1) });
      push({ activityProgress: stepFrame('1001', 1, 1, 'TV PowerOn', -1) });
      push({ activityProgress: completedFrame('1001', 1) });
      http.post.mockResolvedValueOnce({
        success: true,
        activity: '1001',
        toggleDevices: [{ id: '4', name: 'Projector', command: 'PowerToggle' }],
      });

      expect(await control.resend()).toEqual([
        { id: '4', name: 'Projector', command: 'PowerToggle' },
      ]);
      expect(http.post).toHaveBeenCalledWith('/api/activity/help', { activity: '1001' });
      expect(control.failure).toBeNull();
    });

    it('keeps the failure when the Hub refuses to send it again', async () => {
      const { http, control, push } = setup({ state: activityState('-1', 1) });
      push({ activityProgress: stepFrame('1001', 1, 1, 'TV PowerOn', -1) });
      push({ activityProgress: completedFrame('1001', 1) });
      http.post.mockRejectedValueOnce(new HubError('http', 'Interlock busy', { status: 409 }));

      expect(await control.resend()).toBeNull();
      expect(control.failure).not.toBeNull();
      expect(control.error).toMatchObject({ action: 'resend', message: 'Interlock busy' });
    });
  });

  describe('power off and the sleep timer', () => {
    it('turns everything off at once', async () => {
      const { http, control } = setup({ state: activityState('1001', 2) });
      const done = control.powerOff();
      flushSync();
      expect(control.target).toBe('-1');
      await done;
      expect(http.post).toHaveBeenCalledWith('/api/activity-stop', {});
    });

    it('sets the timer for the running activity only', async () => {
      const { http, control, push } = setup();
      await control.setSleepTimer(30);
      expect(http.post).not.toHaveBeenCalled();

      push({ activityState: activityState('1001', 2) });
      await control.setSleepTimer(30);
      expect(http.post).toHaveBeenCalledWith('/api/sleep-timer', { minutes: 30, activity: '1001' });
    });

    it('reports a timer the Hub refused', async () => {
      const { http, control } = setup({ state: activityState('1001', 2) });
      http.post.mockRejectedValueOnce(
        new HubError('http', 'that activity is no longer running', { status: 409 }),
      );
      await control.setSleepTimer(0);
      expect(control.error).toEqual({
        action: 'sleep_timer',
        message: 'that activity is no longer running',
      });
    });

    it('knows whether the Hub has the sleep timer', () => {
      const { hub, control, push } = setup();
      expect(control.sleepTimerSupported).toBe(false);
      push({
        snapshot: {
          ...hub.snapshot!,
          hub: { ...hub.snapshot!.hub, capabilities: ['events', 'sleep_timer'] },
        },
      });
      expect(control.sleepTimerSupported).toBe(true);
    });
  });
});
