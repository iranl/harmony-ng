import { render } from '@testing-library/svelte';
import { tick, type ComponentProps } from 'svelte';
import { expect, it } from 'vitest';
import { POWER_OFF_ID } from '../../lib/services/activities';
import ActivityAnnouncer from './ActivityAnnouncer.svelte';

type Control = ComponentProps<typeof ActivityAnnouncer>['control'];

function setup(state: Partial<Control>) {
  const activities = [
    { id: '1001', name: 'Watch TV' },
    { id: '1002', name: 'Listen to Music' },
  ] as NonNullable<Control['activities']>;
  const control = $state<Control>({
    activities,
    activityById: (id) => activities.find((activity) => activity.id === id),
    currentId: null,
    phase: 'off',
    queued: null,
    target: null,
    transitioning: false,
    ...state,
  });
  const { container } = render(ActivityAnnouncer, { control });
  const said = async (change: Partial<Control> = {}) => {
    Object.assign(control, change);
    await tick();
    return container.querySelector('[aria-live="polite"]')?.textContent;
  };
  return said;
}

it('says the start with the request that waits, the running activity, then the power off', async () => {
  const said = setup({});
  expect(await said()).toBe('');
  expect(await said({ transitioning: true, phase: 'starting', target: '1001' })).toBe(
    'Starting Watch TV…',
  );
  expect(await said({ queued: '1002' })).toBe('Starting Watch TV… Next: Listen to Music');
  expect(
    await said({ transitioning: false, phase: 'running', currentId: '1001', queued: null }),
  ).toBe('Watch TV · Running');
  expect(await said({ transitioning: true, phase: 'stopping', target: POWER_OFF_ID })).toBe(
    'Turning off…',
  );
  expect(await said({ transitioning: false, phase: 'off' })).toBe('Everything’s off');
});

it('does not say the state found on opening, nor the same one after a loss of the Hub', async () => {
  const said = setup({ phase: 'unknown', activities: null });
  const { activities } = { activities: [] as NonNullable<Control['activities']> };
  expect(await said({ phase: 'running', currentId: '1001', activities })).toBe('');
  expect(await said({ phase: 'unknown' })).toBe('');
  expect(await said({ phase: 'running' })).toBe('');
  expect(await said({ phase: 'off' })).toBe('Everything’s off');
});
