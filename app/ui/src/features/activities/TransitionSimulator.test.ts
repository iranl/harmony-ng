import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it } from 'vitest';
import { useCatalogForTests } from '../../lib/i18n/index.svelte';
import { pseudoCatalog } from '../../lib/i18n/pseudo';
import type { Activity, ActivityStep, Device } from '../../lib/services/types';
import {
  movie,
  powerOffEntry,
  transitionActivities,
  transitionDevices,
  watchTv,
} from '../../test/fixtures/transition';
import TransitionSimulator from './TransitionSimulator.svelte';

function open(activities: Activity[] = transitionActivities, devices = transitionDevices) {
  const view = render(TransitionSimulator, { activities, devices });
  const user = userEvent.setup();
  const pick = async (from: string, to: string) => {
    await user.selectOptions(screen.getByRole('combobox', { name: 'From' }), from);
    await user.selectOptions(screen.getByRole('combobox', { name: 'To' }), to);
    await user.click(screen.getByRole('button', { name: 'Simulate' }));
  };
  return { ...view, user, pick };
}

const lists = () => screen.queryAllByRole('list');
const rowsOf = (list: HTMLElement) =>
  within(list)
    .getAllByRole('listitem')
    .map((item) => item.textContent?.replace(/\s+/g, ' ').trim());

afterEach(() => useCatalogForTests(null));

describe('TransitionSimulator', () => {
  it('starts from Power off to the first activity, Power off last in To', () => {
    open([...transitionActivities, powerOffEntry]);
    const from = screen.getByRole('combobox', { name: 'From' });
    const to = screen.getByRole('combobox', { name: 'To' });
    expect(from).toHaveValue('-1');
    expect(to).toHaveValue('1001');
    const labels = (select: HTMLElement) =>
      within(select)
        .getAllByRole('option')
        .map((option) => option.textContent);
    // The Power off entry is offered once, under its own label.
    const names = ['Watch TV', 'Listen to Music', 'Movie', 'Empty', 'Game'];
    expect(labels(from)).toEqual(['Power Off', ...names]);
    expect(labels(to)).toEqual([...names, 'Power Off']);
    expect(lists()).toEqual([]);
    // What the preview leaves out of the Hub's rules.
    expect(
      screen.getByText(/^Not shown: how the Hub powers Home Assistant devices/),
    ).toBeInTheDocument();
  });

  it('shows the summary, the timeline with its markers and the background queue', async () => {
    const { pick } = open();
    await pick('Movie', 'Watch TV');

    expect(screen.getByRole('heading', { name: 'Simulated transition' })).toBeInTheDocument();
    expect(screen.getByText('Movie → Watch TV')).toBeInTheDocument();
    expect(screen.getByText('6 steps')).toBeInTheDocument();
    expect(screen.getByText('Switched at 2.4 s (2,400 ms)')).toBeInTheDocument();
    expect(screen.getByText('All sent at 2.8 s (2,800 ms)')).toBeInTheDocument();
    const [main, background] = lists();
    expect(rowsOf(main!)).toEqual([
      'Movie counts as stopped at 0.0 s; the rest of its stop steps runs in the background Handover',
      '1. Enter Watch TV Send PowerOn to TV (250 ms, at 0.0 s) Command',
      '2. Enter Watch TV Wait 1,500 ms (0.3 s to 1.8 s) Delay',
      // Its key is held 400 ms, then the 250 ms delay.
      '3. Enter Watch TV Send Input HDMI 1 to TV (650 ms, at 1.8 s) Command',
      'The remote and the app switch to Watch TV at 2.4 s (2,400 ms) Switched',
    ]);
    expect(screen.getByRole('heading', { name: 'Background queue' })).toBeInTheDocument();
    expect(screen.getByText('3 commands')).toBeInTheDocument();
    expect(rowsOf(background!)).toEqual([
      '4. Stop tail of Movie Send PowerToggle to Projector at 0.2 s (200 ms) Deferred',
      '5. Start tail of Watch TV Send Play to Receiver at 2.4 s (2,400 ms) Deferred',
      '6. Start tail of Watch TV Send PowerOn to Receiver at 2.6 s (2,550 ms) Deferred',
    ]);
  });

  it('shows the rules of a step on a Hub that has them, and that a wait takes longer', async () => {
    const start = (watchTv.startSequence as ActivityStep[]).slice(0, 3);
    const enter = { type: 'Command', deviceId: '2002', command: 'KEY_ENTER' };
    const ruled: Activity = {
      ...watchTv,
      startSequence: [
        { ...start[0]!, on_fail: 'retry' },
        { ...enter, complete: 'acked', on_fail: 'abort' },
        { type: 'Switched' },
        { ...enter, complete: 'acked' },
      ],
    };
    const { pick, rerender } = open([ruled, movie]);
    await pick('Movie', 'Watch TV');
    expect(screen.queryByText(/if it fails/)).toBeNull();
    expect(screen.queryByText(/can take longer than shown/)).toBeNull();

    await rerender({ rules: true });
    const [main, background] = lists();
    expect(rowsOf(main!)).toEqual(
      expect.arrayContaining([
        expect.stringMatching(/PowerOn to TV .* Sent again if it fails Command$/),
        expect.stringMatching(/KEY_ENTER .* Waits for confirmation · Stops if it fails Command$/),
      ]),
    );
    expect(rowsOf(background!).at(-1)).toMatch(/ Waits for confirmation Deferred$/);
    expect(
      screen.getByText('Steps that wait for confirmation can take longer than shown.'),
    ).toBeInTheDocument();
  });

  it('shows the state a step waits for, and that it takes longer', async () => {
    const step = { type: 'Command', deviceId: '2002', command: 'KEY_ENTER' };
    const verified = { ...step, complete: 'verified', verify: { condition: 'on' } };
    const devices = transitionDevices.map((device) =>
      device.id === '2002' ? { ...device, stateSource: 'probe' as const } : device,
    );
    const ruled = { ...watchTv, startSequence: [verified, { type: 'Switched' }, verified] };
    const { pick, rerender } = open([ruled, movie], devices);
    await rerender({ rules: true });
    await pick('Movie', 'Watch TV');
    expect(screen.getAllByText('Waits for the state “On”')).toHaveLength(2);
    expect(screen.getByText(/can take longer than shown/)).toBeInTheDocument();
  });

  it('announces the summary only', async () => {
    const { pick } = open();
    await pick('Watch TV', 'Game');
    const live = document.querySelector('[aria-live]');
    expect(live?.textContent).toBe(
      'Watch TV → Game. 3 steps. Switched at 1.2 s (1,150 ms). All sent at 1.2 s (1,150 ms)',
    );
    expect(screen.getByText('2. Power off Receiver').closest('[aria-live]')).toBeNull();

    await pick('Game', 'Game');
    expect(live?.textContent).toBe('Already on this activity: nothing to do.');
  });

  it('names a device by its model, else its id, and the Hub by nothing', async () => {
    const devices: Device[] = [
      { id: '7', name: '', model: 'Beam-2', type: 'IR', commands: [], powerOnDelay: 0 },
    ];
    const steps = {
      ...watchTv,
      deviceIds: [],
      startSequence: [
        { type: 'Command', deviceId: '7', command: 'Up' },
        { type: 'Command', deviceId: '8', command: 'Down' },
        { type: 'BTCommand', deviceId: '0', command: 'HID:KEY_HOME' },
      ],
    };
    const { pick } = open([steps], devices);
    await pick('Power Off', 'Watch TV');
    expect(rowsOf(lists()[0]!).slice(0, 3)).toEqual([
      '1. Enter Watch TV Send Up to Beam-2 (250 ms, at 0.0 s) Command',
      '2. Enter Watch TV Send Down to Device 8 (250 ms, at 0.3 s) Command',
      '3. Enter Watch TV Send HID:KEY_HOME (250 ms, at 0.5 s) Command',
    ]);
  });

  it('says that the Hub picks the steps of an If step', async () => {
    const condition = { type: 'If', then: [], else: [] };
    const steps = {
      ...watchTv,
      deviceIds: [],
      startSequence: [condition, { type: 'Switched' }, condition],
    };
    const { pick } = open([steps], []);
    await pick('Power Off', 'Watch TV');
    const text = 'The Hub checks a device and runs one of two lists of steps';
    expect(lists().flatMap(rowsOf)).toEqual([
      `1. Enter Watch TV ${text} Condition`,
      'The remote and the app switch to Watch TV at 0.0 s (0 ms) Switched',
      `2. Start tail of Watch TV ${text} Deferred`,
    ]);
  });

  it('names the Power off entry by its own label', async () => {
    const { pick } = open([...transitionActivities, powerOffEntry]);
    await pick('Power Off', 'Empty');
    expect(screen.getByText('Power Off → Empty')).toBeInTheDocument();
  });

  it('says so when both sides are the same activity, and closes back to Simulate', async () => {
    const { pick, user } = open();
    await pick('Movie', 'Movie');
    expect(screen.getAllByText('Already on this activity: nothing to do.')).toHaveLength(2);
    expect(lists()).toEqual([]);

    await user.click(screen.getByRole('button', { name: 'Close' }));
    expect(screen.queryByRole('heading', { name: 'Simulated transition' })).toBeNull();
    expect(screen.getByRole('button', { name: 'Simulate' })).toHaveFocus();
  });

  it('follows the activities and devices as they change, and forgets a deleted activity', async () => {
    const { pick, rerender } = open();
    await pick('Watch TV', 'Movie');
    expect(screen.getByText('Watch TV → Movie')).toBeInTheDocument();
    expect(screen.getByText('2. Power off Receiver')).toBeInTheDocument();

    const renamed = transitionDevices.map((device) =>
      device.id === '2004' ? { ...device, name: 'Amplifier' } : device,
    );
    await rerender({ activities: transitionActivities, devices: renamed });
    expect(screen.getByText('2. Power off Amplifier')).toBeInTheDocument();

    // Movie is gone: the result goes, and To falls back to the first activity.
    const left = transitionActivities.filter((activity) => activity !== movie);
    await rerender({ activities: left, devices: renamed });
    expect(screen.queryByRole('heading', { name: 'Simulated transition' })).toBeNull();
    expect(screen.getByRole('combobox', { name: 'To' })).toHaveValue('1001');
    expect(screen.getByRole('combobox', { name: 'From' })).toHaveValue('1001');
  });

  it('writes every text through the catalogue', async () => {
    useCatalogForTests(pseudoCatalog);
    render(TransitionSimulator, { activities: transitionActivities, devices: transitionDevices });
    const user = userEvent.setup();
    await user.click(screen.getAllByRole('button').at(-1)!);
    const text = document.body.textContent ?? '';
    for (const english of ['Transition preview', 'Simulate', 'Switched at', 'Enter Watch TV']) {
      expect(text).not.toContain(english);
    }
  });
});
