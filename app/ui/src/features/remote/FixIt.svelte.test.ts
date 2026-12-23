import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { ActivityHelpDevice } from '../../lib/services/activities';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import { activityHelpFixture, helpTvFixture } from '../../test/fixtures/activityHelp';
import { deviceStateOnFixture } from '../../test/fixtures/deviceState';
import { activityHarness, activityState } from '../../test/harness/activity-hub.svelte';
import FixIt from './FixIt.svelte';

const stops: (() => void)[] = [];

function setup({ canResend = true }: { canResend?: boolean } = {}) {
  const harness = activityHarness({ state: activityState('1001', 2) });
  stops.push(harness.stop);
  let devices: ActivityHelpDevice[] = activityHelpFixture.devices;
  const list = vi.fn(async (): Promise<unknown> => ({ ...activityHelpFixture, devices }));
  const post = vi.fn(async (path: string, body: unknown): Promise<unknown> => {
    void body;
    return path === '/api/activity/help'
      ? { success: true, activity: '1001', toggleDevices: [{ id: '2002', name: 'Amplifier' }] }
      : { ok: true, state: 'started' };
  });
  render(FixIt, {
    activityId: '1001',
    control: harness.control,
    hub: harness.hub,
    http: { get: list, post } as unknown as HubHttpClient,
    canResend,
  });
  return {
    ...harness,
    list,
    post,
    user: userEvent.setup(),
    /** What the Hub lists from now on. */
    answer: (next: ActivityHelpDevice[]) => (devices = next),
  };
}

const card = (name: string) => screen.findByRole('region', { name });
const resend = () => screen.queryByRole('button', { name: 'Resend everything that’s needed' });

describe('FixIt', () => {
  beforeEach(() => setLocale('en'));
  afterEach(() => {
    for (const stop of stops.splice(0)) stop();
  });

  it('has a card per device, each fix with its hint, and keeps one not needed usable', async () => {
    const { list, post, user } = setup();

    const tv = within(await card('TV'));
    expect(list).toHaveBeenCalledWith('/api/activity/help?activity=1001');
    expect(tv.getByRole('button', { name: 'Switch to HDMI 1 TV' })).toHaveAccessibleDescription(
      'Now on HDMI 2',
    );
    const off = tv.getByRole('button', { name: 'It’s off TV' });
    expect(off).toHaveAccessibleDescription('Already on');
    expect(
      within(await card('Amplifier')).getByRole('button', { name: 'It’s off Amplifier' }),
    ).toHaveAccessibleDescription('State unknown');

    await user.click(off);
    expect(post).toHaveBeenCalledWith('/api/activity/help/fix', { device: '2001', fix: 'power' });
    expect(await screen.findByText('Sent to TV.')).toBeInTheDocument();
  });

  it('reads the list again after a fix, on a new power or input and when the Hub is done', async () => {
    const { answer, list, push, user } = setup();
    await user.click(within(await card('TV')).getByRole('button', { name: 'Switch to HDMI 1 TV' }));
    await vi.waitFor(() => expect(list).toHaveBeenCalledTimes(2));

    answer([
      { ...helpTvFixture, input: { ...helpTvFixture.input, observed: 'HDMI 1', needed: false } },
    ]);
    push({ deviceStates: { '2001': deviceStateOnFixture } });
    await vi.waitFor(() =>
      expect(
        screen.getByRole('button', { name: 'Switch to HDMI 1 TV' }),
      ).toHaveAccessibleDescription('Already selected'),
    );
    push({ activityState: activityState('1001', 2) });
    expect(list).toHaveBeenCalledTimes(4);
  });

  it('leaves the Hub alone when only the volume or what plays changes', async () => {
    const { list, push } = setup();
    await card('TV');
    push({ deviceStates: { '2001': deviceStateOnFixture } });
    expect(list).toHaveBeenCalledTimes(2);

    push({ deviceStates: { '2001': { ...deviceStateOnFixture, volume: 0.4 } } });
    push({ deviceStates: { '2001': { ...deviceStateOnFixture, playing: 'paused', app: null } } });
    expect(list).toHaveBeenCalledTimes(2);

    push({ deviceStates: { '2001': { ...deviceStateOnFixture, power: 'off' } } });
    expect(list).toHaveBeenCalledTimes(3);
  });

  it('sends everything again for an admin, and names the toggles left out', async () => {
    const { control, post, user } = setup();
    control.failure = { target: '1001', activity: '1001', count: 1, steps: [] };

    await user.click(resend()!);
    expect(post).toHaveBeenCalledWith('/api/activity/help', { activity: '1001' });
    expect(
      await screen.findByText(
        'Sent again, except the power key of Amplifier: check that they are on.',
      ),
    ).toBeInTheDocument();
    expect(control.failure).toBeNull();
  });

  it('leaves the whole sequence to admins, the single fixes to everyone', async () => {
    setup({ canResend: false });

    expect(await card('TV')).toBeInTheDocument();
    expect(resend()).toBeNull();
  });

  it('sends one fix at a time, and says when the Hub is busy', async () => {
    const { post, user } = setup();
    const tv = within(await card('TV'));
    let refuse!: (error: Error) => void;
    post.mockImplementationOnce(() => new Promise((_, reject) => (refuse = reject)));

    await user.click(tv.getByRole('button', { name: 'It’s off TV' }));
    await user.click(tv.getByRole('button', { name: 'Switch to HDMI 1 TV' }));
    expect(post).toHaveBeenCalledTimes(1);

    refuse(new HubError('http', 'Busy: device 3 is being powered', { status: 409 }));
    expect(
      await screen.findByText('The Hub is still sending commands. Try again in a moment.'),
    ).toBeInTheDocument();
  });

  it('says why the list cannot be read, and reads it again on Retry', async () => {
    const { list, push, user } = setup();
    await card('TV');
    list.mockRejectedValueOnce(new HubError('http', 'Activity is not running', { status: 409 }));
    push({ deviceStates: { '2001': deviceStateOnFixture } });

    expect(await screen.findByText('This activity is no longer running.')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Retry' }));
    await vi.waitFor(() =>
      expect(screen.queryByText('This activity is no longer running.')).toBeNull(),
    );
  });
});
