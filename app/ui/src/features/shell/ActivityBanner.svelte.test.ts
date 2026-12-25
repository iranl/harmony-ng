import { cleanup, render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import { HubError } from '../../lib/services/http';
import { sleepTimerStartedFixture } from '../../test/fixtures/sleepTimer';
import {
  activityHarness,
  activityState,
  completedFrame,
  stepFrame,
} from '../../test/harness/activity-hub.svelte';
import ActivityBanner from './ActivityBanner.svelte';

const stops: (() => void)[] = [];

async function setup({
  state = activityState('-1', 0),
  canRepair = true,
  details = true,
  wide = false,
}: {
  state?: ReturnType<typeof activityState>;
  canRepair?: boolean;
  details?: boolean;
  wide?: boolean;
} = {}) {
  const harness = activityHarness({ state });
  stops.push(harness.stop);
  const snackbar = { show: vi.fn() };
  const { rerender } = render(ActivityBanner, {
    control: harness.control,
    canRepair,
    details,
    wide,
    snackbar,
  });
  await screen.findByRole('region', { name: 'Activities' });
  return { ...harness, snackbar, rerender, user: userEvent.setup() };
}

function failStart(push: ReturnType<typeof activityHarness>['push']): void {
  push({ activityState: activityState('-1', 1) });
  push({ activityProgress: stepFrame('1001', 1, 2, 'TV PowerOn') });
  push({ activityProgress: stepFrame('1001', 2, 2, 'Amp InputHdmi1', -6) });
  push({ activityState: activityState('1001', 2), activityProgress: null });
  push({ activityProgress: completedFrame('1001', 1) });
}

describe('ActivityBanner', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  afterEach(() => {
    for (const stop of stops.splice(0)) stop();
    vi.useRealTimers();
  });

  it('starts an activity from its button, and Power Off is off while everything is', async () => {
    const { http, user } = await setup();

    expect(screen.getByRole('button', { name: 'Power Off' })).toBeDisabled();
    await user.click(screen.getByRole('button', { name: 'Watch TV' }));
    expect(http.post).toHaveBeenCalledWith('/api/activity-start', { activity: '1001' });
  });

  it('names Power Off by its text, or by its tooltip and label as an icon on a wide bar', async () => {
    await setup();
    const text = screen.getByRole('button', { name: 'Power Off' });
    expect(text).toHaveTextContent('Power Off');
    expect(text).not.toHaveAttribute('title');
    cleanup();

    await setup({ wide: true });
    const icon = screen.getByRole('button', { name: 'Power Off' });
    expect(icon).toHaveTextContent('');
    expect(icon).toHaveAttribute('title', 'Power Off');
  });

  it('marks the running activity and turns it off at once, without asking', async () => {
    const { http, user } = await setup({ state: activityState('1002', 2) });

    const running = screen.getByRole('button', { name: 'Listen to Music' });
    expect(running).toHaveAttribute('aria-pressed', 'true');
    await user.click(running);
    expect(http.post).not.toHaveBeenCalled();

    await user.click(screen.getByRole('button', { name: 'Power Off' }));
    expect(http.post).toHaveBeenCalledWith('/api/activity-stop', {});
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('disables the controls while the Hub is out of reach', async () => {
    const { push } = await setup({ state: activityState('1001', 2) });
    push({ connection: 'unreachable' });

    expect(screen.getByRole('button', { name: 'Watch TV' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Power Off' })).toBeDisabled();
  });

  it('shows a start step by step, the request queued behind it, and cancels it', async () => {
    const { http, push, user } = await setup();
    push({ activityState: activityState('-1', 1, '1002') });
    push({ activityProgress: stepFrame('1001', 2, 3, 'TV PowerOn') });

    expect(screen.getByText('Starting Watch TV…')).toBeInTheDocument();
    expect(screen.getByText('Step 2 of 3 · TV PowerOn')).toBeInTheDocument();
    expect(screen.getByText('Next: Listen to Music')).toBeInTheDocument();
    expect(screen.getByRole('progressbar', { name: 'Starting Watch TV…' })).toBeInTheDocument();
    // A power off asked now is queued by the Hub behind the start.
    expect(screen.getByRole('button', { name: 'Power Off' })).toBeEnabled();

    await user.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(http.post).toHaveBeenCalledWith('/api/activity-cancel', {});
  });

  it('leaves the transition and its failure to the Remote tab', async () => {
    const { push } = await setup({ details: false });
    push({ activityState: activityState('-1', 1) });
    push({ activityProgress: stepFrame('1001', 1, 2, 'TV PowerOn') });
    expect(screen.queryByText('Starting Watch TV…')).toBeNull();

    failStart(push);
    expect(screen.queryByRole('alert')).toBeNull();
    expect(screen.getByRole('button', { name: 'Power Off' })).toBeEnabled();
  });

  it('has no Cancel while turning off', async () => {
    const { push } = await setup({ state: activityState('1001', 3, '1002') });
    push({ activityProgress: stepFrame('-1', 1, 2, 'TV PowerOff') });

    expect(screen.getByText('Turning off…')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Cancel' })).toBeNull();
  });

  it('offers Retry, Fix and Stop for steps a start could not send', async () => {
    const { http, push, snackbar, user } = await setup();
    failStart(push);

    expect(screen.getByRole('alert')).toHaveTextContent('1 step of Watch TV was not sent.');
    expect(screen.getByText('Amp InputHdmi1 · Unknown command')).toBeInTheDocument();
    expect(screen.getByRole('link', { name: 'Fix' })).toHaveAttribute(
      'href',
      '#/activities/1001/edit',
    );

    await user.click(screen.getByRole('button', { name: 'Retry' }));
    expect(http.post).toHaveBeenCalledWith('/api/activity/help', { activity: '1001' });
    expect(snackbar.show).toHaveBeenCalledWith('Sent again.');
    expect(screen.queryByRole('alert')).toBeNull();
  });

  it('starts again on Retry when a step ended the start', async () => {
    const { http, push, user } = await setup();
    push({ activityState: activityState('-1', 1) });
    push({ activityProgress: stepFrame('1001', 1, 2, 'TV PowerOn', -1) });
    push({ activityState: activityState('-1', 0), activityProgress: null });
    push({ activityProgress: { ...completedFrame('-1', 1), desc: 'Transition failed' } });

    expect(screen.getByRole('alert')).toHaveTextContent('1 step of Watch TV was not sent.');
    await user.click(screen.getByRole('button', { name: 'Retry' }));
    expect(http.post).toHaveBeenCalledWith('/api/activity-start', { activity: '1001' });
  });

  it('stops the activity whose start failed: the power off replaces the failure', async () => {
    const { http, push, user } = await setup();
    failStart(push);

    await user.click(screen.getByRole('button', { name: 'Stop' }));
    expect(http.post).toHaveBeenCalledWith('/api/activity-stop', {});
    expect(screen.queryByRole('alert')).toBeNull();
    expect(screen.getByText('Turning off…')).toBeInTheDocument();
  });

  it('hides the failure on Close, without sending anything', async () => {
    const { http, push, user } = await setup();
    failStart(push);

    await user.click(screen.getByRole('button', { name: 'Close' }));
    expect(screen.queryByRole('alert')).toBeNull();
    expect(http.post).not.toHaveBeenCalled();
  });

  it('leaves Retry and Fix to admins', async () => {
    const { push } = await setup({ canRepair: false });
    failStart(push);

    expect(screen.getByRole('alert')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Retry' })).toBeNull();
    expect(screen.queryByRole('link', { name: 'Fix' })).toBeNull();
    expect(screen.getByRole('button', { name: 'Stop' })).toBeInTheDocument();
  });

  it('says which power toggles Retry left out', async () => {
    const { http, push, snackbar, user } = await setup();
    failStart(push);
    http.post.mockResolvedValueOnce({
      success: true,
      activity: '1001',
      toggleDevices: [{ id: '4', name: 'Projector', command: 'PowerToggle' }],
    });

    await user.click(screen.getByRole('button', { name: 'Retry' }));
    expect(snackbar.show).toHaveBeenCalledWith(
      'Sent again, except the power key of Projector: check that they are on.',
    );
  });

  it('reports a refused start in a snackbar that can send it again', async () => {
    const { http, snackbar, user } = await setup();
    http.post.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));

    await user.click(screen.getByRole('button', { name: 'Watch TV' }));
    await waitFor(() => expect(snackbar.show).toHaveBeenCalledOnce());
    const [message, options] = snackbar.show.mock.calls[0];
    expect(message).toBe('Could not start Watch TV: Cannot reach the Hub');
    expect(options.action.label).toBe('Retry');

    options.action.onclick();
    expect(http.post).toHaveBeenCalledTimes(2);
  });

  it('reports an error once, also when the banner is mounted again', async () => {
    const { control, http, snackbar, user } = await setup();
    http.post.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
    await user.click(screen.getByRole('button', { name: 'Watch TV' }));
    await waitFor(() => expect(snackbar.show).toHaveBeenCalledOnce());
    expect(control.error).toBeNull();

    render(ActivityBanner, { control, canRepair: true, details: true, snackbar });
    expect(snackbar.show).toHaveBeenCalledOnce();
  });

  describe('sleep timer', () => {
    function withSleepTimer({ hub, push }: Awaited<ReturnType<typeof setup>>): void {
      push({
        snapshot: {
          ...hub.snapshot!,
          hub: { ...hub.snapshot!.hub, capabilities: ['sleep_timer'] },
        },
      });
    }

    async function running({ wide = false } = {}) {
      const harness = await setup({ state: activityState('1001', 2), wide });
      withSleepTimer(harness);
      return harness;
    }

    it('is offered only while an activity runs on a Hub that has it', async () => {
      const harness = await setup({ state: activityState('1001', 2) });
      expect(screen.queryByRole('button', { name: 'Sleep timer' })).toBeNull();

      withSleepTimer(harness);
      expect(screen.getByRole('button', { name: 'Sleep timer' })).toBeInTheDocument();
      harness.push({ activityState: activityState('-1', 0) });
      expect(screen.queryByRole('button', { name: 'Sleep timer' })).toBeNull();
    });

    it('is an icon on a wide bar until it runs, then says the time left', async () => {
      const { push } = await running({ wide: true });
      const trigger = screen.getByRole('button', { name: 'Sleep timer' });
      expect(trigger).toHaveTextContent('');
      expect(trigger).toHaveAttribute('title', 'Sleep timer');

      push({ sleepTimer: { ...sleepTimerStartedFixture, activity: '1001', remainingS: 1800 } });
      await waitFor(() => expect(trigger).toHaveAccessibleName('Off in 30 minutes'));
      expect(trigger).toHaveTextContent('Off in 30 minutes');
      expect(trigger).not.toHaveAttribute('title');

      push({ sleepTimer: null });
      await waitFor(() => expect(trigger).toHaveAccessibleName('Sleep timer'));
      expect(trigger).toHaveTextContent('');
    });

    it('starts the timer for a picked delay', async () => {
      const { http, user } = await running();

      await user.click(screen.getByRole('button', { name: 'Sleep timer' }));
      const menu = screen.getByRole('menu', { name: 'Sleep timer' });
      expect(within(menu).queryByRole('menuitem', { name: 'Cancel the timer' })).toBeNull();
      // The legacy page's delays, 15 minutes to 4 hours.
      expect(
        within(menu)
          .getAllByRole('menuitem')
          .map((item) => item.textContent?.trim()),
      ).toEqual([
        '15 minutes',
        '30 minutes',
        '45 minutes',
        '1 hour',
        '90 minutes',
        '2 hours',
        '3 hours',
        '4 hours',
      ]);
      await user.click(within(menu).getByRole('menuitem', { name: '1 hour' }));

      expect(http.post).toHaveBeenCalledWith('/api/sleep-timer', { minutes: 60, activity: '1001' });
    });

    it('shows the time left as it goes down, and cancels it', async () => {
      vi.useFakeTimers({ toFake: ['setInterval', 'Date'] });
      const { http, push, user } = await running();
      push({ sleepTimer: { ...sleepTimerStartedFixture, activity: '1001', remainingS: 1800 } });

      const trigger = screen.getByRole('button', { name: 'Off in 30 minutes' });
      vi.advanceTimersByTime(90_000);
      await waitFor(() => expect(trigger).toHaveTextContent('Off in 29 minutes'));
      // A new deadline counts from its own event.
      push({ sleepTimer: { ...sleepTimerStartedFixture, activity: '1001', remainingS: 1800 } });
      await waitFor(() => expect(trigger).toHaveTextContent('Off in 30 minutes'));

      await user.click(trigger);
      await user.click(screen.getByRole('menuitem', { name: 'Cancel the timer' }));
      expect(http.post).toHaveBeenCalledWith('/api/sleep-timer', { minutes: 0, activity: '1001' });
    });

    it('goes on counting while another tab hides it', async () => {
      vi.useFakeTimers({ toFake: ['setInterval', 'Date'] });
      const { push, rerender } = await running();
      push({ sleepTimer: { ...sleepTimerStartedFixture, activity: '1001', remainingS: 1800 } });
      expect(screen.getByRole('button', { name: 'Off in 30 minutes' })).toBeInTheDocument();

      await rerender({ hideSwitcher: true });
      expect(screen.queryByRole('button', { name: /^Off in/ })).toBeNull();
      vi.advanceTimersByTime(20 * 60_000);
      await rerender({ hideSwitcher: false });
      expect(screen.getByRole('button', { name: 'Off in 10 minutes' })).toBeInTheDocument();
    });
  });
});
