import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it } from 'vitest';
import { useCatalogForTests } from '../../lib/i18n/index.svelte';
import { pseudoCatalog } from '../../lib/i18n/pseudo';
import type { Activity, Device } from '../../lib/services/types';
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
    expect(labels(from)).toEqual(['Power Off', 'Watch TV', 'Listen to Music', 'Movie', 'Empty']);
    expect(labels(to)).toEqual(['Watch TV', 'Listen to Music', 'Movie', 'Empty', 'Power Off']);
    expect(lists()).toEqual([]);
  });

  it('shows the summary, the timeline with its markers and the background queue', async () => {
    const { pick } = open();
    await pick('Movie', 'Watch TV');

    expect(screen.getByRole('heading', { name: 'Simulated transition' })).toBeInTheDocument();
    expect(screen.getByText('Movie → Watch TV')).toBeInTheDocument();
    expect(screen.getByText('11 steps')).toBeInTheDocument();
    expect(screen.getByText('Switched at 4.6 s (4,550 ms)')).toBeInTheDocument();
    expect(screen.getByText('All sent at 5.0 s (4,950 ms)')).toBeInTheDocument();
    const [main, background] = lists();
    expect(rowsOf(main!)).toEqual([
      'Movie counts as stopped at 0.0 s; the rest of its stop steps runs in the background Handover',
      '1. Power off Projector Send PowerToggle to Projector (250 ms, at 0.0 s) Command',
      '2. Power on Receiver Send Play to Receiver (0 ms, at 0.3 s) Command',
      '3. Power on Receiver Wait 50 ms (0.3 s to 0.3 s) Delay',
      '4. Power on Media Player Send PowerToggle to Media Player (250 ms, at 0.3 s) Command',
      '5. Warm-up Wait 2,000 ms (0.6 s to 2.6 s) Delay',
      '6. Enter Watch TV Send PowerOn to TV (250 ms, at 2.6 s) Command',
      '7. Enter Watch TV Wait 1,500 ms (2.8 s to 4.3 s) Delay',
      '8. Enter Watch TV Send Input HDMI 1 to TV (250 ms, at 4.3 s) Command',
      'The remote and the app switch to Watch TV at 4.6 s (4,550 ms) Switched',
    ]);
    expect(screen.getByRole('heading', { name: 'Background queue' })).toBeInTheDocument();
    expect(screen.getByText('3 commands')).toBeInTheDocument();
    expect(rowsOf(background!)).toEqual([
      '9. Stop tail of Movie Send PowerToggle to Projector at 0.2 s (200 ms) Deferred',
      '10. Start tail of Watch TV Send Play to Receiver at 4.6 s (4,550 ms) Deferred',
      '11. Start tail of Watch TV Send Play to Receiver at 4.7 s (4,700 ms) Deferred',
    ]);
  });

  it('names a device by its model, else its id, and the Hub by nothing', async () => {
    const devices: Device[] = [{ id: '7', name: '', model: 'Beam-2', type: 'IR', commands: [] }];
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

  it('names the Power off entry by its own label', async () => {
    const { pick } = open([...transitionActivities, powerOffEntry]);
    await pick('Power Off', 'Empty');
    expect(screen.getByText('Power Off → Empty')).toBeInTheDocument();
  });

  it('says so when both sides are the same activity, and closes', async () => {
    const { pick, user } = open();
    await pick('Movie', 'Movie');
    expect(screen.getByText('Already on this activity: nothing to do.')).toBeInTheDocument();
    expect(lists()).toEqual([]);

    await user.click(screen.getByRole('button', { name: 'Close' }));
    expect(screen.queryByRole('heading', { name: 'Simulated transition' })).toBeNull();
  });

  it('follows the activities and devices as they change, and forgets a deleted activity', async () => {
    const { pick, rerender } = open();
    await pick('Watch TV', 'Movie');
    expect(screen.getByText('Watch TV → Movie')).toBeInTheDocument();
    expect(screen.getByText('4. Power off TV')).toBeInTheDocument();

    const renamed = transitionDevices.map((device) =>
      device.id === '2001' ? { ...device, name: 'Big TV' } : device,
    );
    await rerender({ activities: transitionActivities, devices: renamed });
    expect(screen.getByText('4. Power off Big TV')).toBeInTheDocument();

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
