import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';
import type { ActivityStep, Device } from '../../../lib/services/types';
import { commandStep, delayStep, switchedStep } from '../sequence';
import SequenceListHost from '../../../test/harness/SequenceListHost.svelte';

const lamp: Device = { id: '9', name: 'Lamp', type: 'Light', commands: ['On', 'PowerOff'] };
const tv: Device = {
  id: '3',
  name: 'TV',
  type: 'Television',
  commands: ['PowerOn', 'Mute', 'InputHdmi1'],
  inputs: [{ name: 'HDMI 1', command: 'InputHdmi1' }],
  stateSource: 'plugin',
  plugin: 'tv',
};
const box: Device = {
  id: '5',
  name: 'Box',
  type: 'BT',
  commands: [{ name: 'Home', keyCode: 'HID:KEY_HOME' }],
  stateSource: 'bt_link',
  bdaddr: 'AA:BB:CC:DD:EE:FF',
};

function list(steps: ActivityStep[], conditions = true, devices = [lamp, tv, box]) {
  const state = { steps };
  render(SequenceListHost, {
    steps,
    devices,
    conditions,
    rules: true,
    onsteps: (next: ActivityStep[]) => (state.steps = next),
  });
  return state;
}

const box_ = (name: string, within_?: HTMLElement) =>
  (within_ ? within(within_) : screen).getByRole('combobox', { name });
const button = (name: string, within_?: HTMLElement) =>
  (within_ ? within(within_) : screen).getByRole('button', { name });
const labels = (select: HTMLElement) =>
  within(select)
    .getAllByRole('option')
    .map((option) => option.textContent);
const branch = (name: string) => screen.getByRole('region', { name });
const message = (text: RegExp) => screen.queryByText(text);
const condition = (n: number) => screen.getByRole('group', { name: `Condition ${n}` });

const stored: ActivityStep = {
  type: 'If',
  when: { deviceId: '3', is: 'on', at: 'start' },
  on_unknown: 'else',
  then: [],
  else: [commandStep('3', 'Mute')],
};

describe('ConditionStep', () => {
  it('is offered only on a Hub that runs conditions', () => {
    list([], false);
    expect(screen.queryByRole('button', { name: 'Add a condition' })).toBeNull();
  });

  it('is made from the button, with no answer yet for a state that is not known', async () => {
    const state = list([]);
    await userEvent.click(button('Add a condition'));
    expect(state.steps).toEqual([
      { type: 'If', when: { deviceId: '3', is: 'on', at: 'start' }, then: [], else: [] },
    ]);
    const unknown = box_('If the state is not known');
    expect(unknown).toHaveDisplayValue('Choose what to do');
    expect(unknown.closest('[data-missing]')).toHaveAttribute('data-missing', 'true');

    await userEvent.selectOptions(unknown, 'else');
    expect(state.steps[0]!.on_unknown).toBe('else');
    expect(labels(unknown)).toEqual(['Run “Then”', 'Run “Otherwise”']);
    expect(unknown.closest('[data-missing]')).toHaveAttribute('data-missing', 'false');
  });

  it('edits the state: device, comparison, input, moment and wait', async () => {
    const state = list([stored]);
    expect(labels(box_('State'))).toEqual(['On', 'Off', 'Input HDMI 1', 'Reachable']);
    expect(screen.queryByRole('group', { name: 'Wait for a known state (seconds)' })).toBeNull();

    await userEvent.selectOptions(box_('State'), 'Input HDMI 1');
    await userEvent.selectOptions(box_('Comparison'), 'Is not');
    await userEvent.selectOptions(box_('When'), 'Now, at this step');
    await userEvent.click(button('More: Wait for a known state (seconds)'));
    expect(state.steps[0]).toEqual({
      ...stored,
      when: { not: { deviceId: '3', is: 'input', value: 'HDMI 1', wait_ms: 1000 } },
    });

    await userEvent.selectOptions(box_('Device', condition(1)), 'Box');
    expect(state.steps[0]!.when).toEqual({ not: { deviceId: '5', is: 'on', wait_ms: 1000 } });
    expect(screen.getByText(/^This state comes from the Bluetooth link/)).toBeInTheDocument();
    await userEvent.selectOptions(box_('State'), 'Reachable');
    expect(state.steps[0]!.when).toEqual({ not: { deviceId: '5', is: 'available' } });
    // True or false at once: nothing to wait for.
    expect(screen.queryByRole('button', { name: /Wait for a known state/ })).toBeNull();
  });

  it('checks several states, all of them or any', async () => {
    const state = list([stored]);
    expect(screen.queryByRole('combobox', { name: 'It is true when' })).toBeNull();
    await userEvent.click(button('Check one more state'));
    await userEvent.selectOptions(box_('State', condition(2)), 'Off');
    const second = { deviceId: '3', is: 'off', at: 'start' };
    expect(state.steps[0]!.when).toEqual({ all: [stored.when, second] });

    await userEvent.selectOptions(box_('It is true when'), 'One of these is true');
    expect(state.steps[0]!.when).toEqual({ any: [stored.when, second] });
    // A third state leaves the choice as it is, and has the focus.
    await userEvent.click(button('Check one more state'));
    expect(state.steps[0]!.when).toEqual({ any: [stored.when, second, stored.when] });
    expect(box_('Device', condition(3))).toHaveFocus();
    // The button of a deleted state goes with it: the focus stays in the condition.
    await userEvent.click(button('Delete condition 3'));
    expect(box_('Device', condition(2))).toHaveFocus();
    await userEvent.click(button('Delete condition 1'));
    expect(state.steps[0]!.when).toEqual(second);
    expect(box_('Device', condition(1))).toHaveFocus();
  });

  it('waits 30 seconds at most', async () => {
    const state = list([{ ...stored, when: { deviceId: '3', is: 'on', wait_ms: 29000 } }]);
    const more = button('More: Wait for a known state (seconds)');
    await userEvent.click(more);
    expect(state.steps[0]!.when).toEqual({ deviceId: '3', is: 'on', wait_ms: 30000 });
    await userEvent.click(more);
    expect(state.steps[0]!.when).toEqual({ deviceId: '3', is: 'on', wait_ms: 30000 });
  });

  it('marks a device that is gone, where Save sends the user', () => {
    list([{ ...stored, when: { deviceId: '77', is: 'on' } }]);
    const device = box_('Device', condition(1));
    expect(device).toHaveDisplayValue('Deleted device');
    expect(device.closest('[data-missing]')).toHaveAttribute('data-missing', 'true');
  });

  it('says what a Bluetooth link cannot tell, not for another source', async () => {
    list([stored]);
    expect(message(/^This state comes from the Bluetooth link/)).toBeNull();
    await userEvent.selectOptions(box_('Device', condition(1)), 'Box');
    expect(message(/^This state comes from the Bluetooth link/)).toBeVisible();
    await userEvent.selectOptions(box_('State'), 'Bluetooth link open');
    expect(message(/^This state comes from the Bluetooth link/)).toBeNull();
  });

  it('checks eight states at most', () => {
    list([{ ...stored, when: { all: Array.from({ length: 8 }, () => stored.when!) } }]);
    expect(screen.queryByRole('button', { name: 'Check one more state' })).toBeNull();
  });

  it('says when the Hub never knows the state, or goes by its commands', () => {
    list([{ ...stored, when: { deviceId: '9', is: 'on' } }]);
    expect(screen.getByText(/^The Hub does not know this state of the device/)).toBeVisible();
  });

  it('says when the Hub goes by its own commands', () => {
    list([{ ...stored, when: { deviceId: '9', is: 'on', assumed: true } }]);
    expect(screen.getByText(/the Hub goes by the commands it sent/)).toBeVisible();
    expect(screen.queryByText(/^The Hub does not know this state/)).toBeNull();
  });

  it('shows an input the device no longer has as an error', () => {
    list([{ ...stored, when: { deviceId: '3', is: 'input', value: 'AV' } }]);
    const state = box_('State');
    expect(state).toHaveDisplayValue('Input AV');
    expect(state).toHaveAccessibleDescription(/cannot have this state/);
    expect(state.closest('[data-missing]')).toHaveAttribute('data-missing', 'true');
  });

  it('edits the steps of each branch, numbered within the step', async () => {
    const state = list([delayStep(), stored]);
    const then = branch('Step 2: Then');
    expect(
      within(then)
        .getAllByRole('button')
        .map((each) => each.textContent.trim()),
    ).toEqual(['Add a command', 'Add a delay']);
    await userEvent.click(button('Add a delay', then));
    await userEvent.click(button('Add a command', then));
    await userEvent.click(button('Move step 2.2 up', then));
    expect(state.steps[1]).toEqual({
      ...stored,
      then: [commandStep('9', ''), delayStep()],
    });
    expect(labels(box_('Step 2.1', then))).toEqual(['Command', 'Delay']);

    await userEvent.click(button('Delete step 2.1', branch('Step 2: Otherwise')));
    expect(state.steps[1]!.else).toEqual([]);
    expect(state.steps[0]).toEqual(delayStep());
  });

  it('offers no power command in a branch, and names a stored one', async () => {
    const power = { ...stored, else: [commandStep('3', 'PowerOn'), commandStep('9', 'On')] };
    list([commandStep('3', 'PowerOn'), power]);
    const rows = within(branch('Step 2: Otherwise')).getAllByRole('listitem');
    const own = box_('Command', rows[0]);
    expect(own).toHaveDisplayValue('PowerOn');
    expect(own).toHaveAccessibleDescription(/^The Hub turns the devices on and off itself/);
    expect(labels(box_('Command', rows[1]))).toEqual(['On']);

    await userEvent.selectOptions(own, 'Mute');
    expect(labels(own)).toEqual(['Mute', 'InputHdmi1']);
    expect(own).not.toHaveAccessibleDescription();
    // The sequence itself may switch a device.
    const first = screen.getAllByRole('listitem')[0]!;
    expect(labels(box_('Command', first))).toContain('PowerOn');
  });

  it('has the rules of the activity in a branch, not those of a device’s power steps', () => {
    // A power toggle is sent again by its state in both; Home is not one of the box's power steps.
    list([
      switchedStep(),
      { ...stored, else: [{ ...commandStep('3', 'Mute'), on_fail: 'abort' }] },
    ]);
    // The If step comes after the Switched point, and so do the steps in it.
    expect(screen.getByText(/^The background steps left are not sent/)).toBeInTheDocument();
  });

  it('keeps a condition with groups in groups, and still edits its branches', async () => {
    const when = { all: [{ deviceId: '3', is: 'on' }, { not: { any: [stored.when!] } }] };
    const state = list([{ ...stored, when }]);
    expect(screen.getByText('all of (TV: On, not (one of (TV: On)))')).toBeInTheDocument();
    expect(screen.queryByRole('combobox', { name: 'State' })).toBeNull();
    await userEvent.click(button('Add a delay', branch('Step 1: Then')));
    expect(state.steps[0]).toEqual({ ...stored, when, then: [delayStep()] });
  });

  it('says that groups naming what is gone stop the save', () => {
    const groups = (deviceId: string) => ({
      all: [{ deviceId: '3', is: 'on' }, { not: { any: [{ deviceId, is: 'on' }] } }],
    });
    list([
      { ...stored, when: groups('77') },
      { ...stored, when: groups('9') },
    ]);
    const gone = message(/delete this step/)!;
    expect(gone).toHaveAttribute('data-missing', 'true');
    gone.focus();
    expect(gone).toHaveFocus();
    const kept = message(/it is kept as it is/)!;
    expect(kept).toHaveAttribute('data-missing', 'false');
  });

  it('starts a state to wait for with “Off” in a branch of the turn-off steps', async () => {
    const waits: ActivityStep = {
      ...commandStep('3', 'Mute'),
      complete: 'verified',
      verify: { condition: 'off' },
    };
    render(SequenceListHost, {
      steps: [{ ...stored, else: [waits] }],
      devices: [tv],
      conditions: true,
      rules: true,
      turnsOff: true,
      onsteps: () => undefined,
    });
    await userEvent.click(screen.getByText(/^Waits for the state “Off”/));
    const states = screen
      .getAllByRole('combobox')
      .map(labels)
      .filter((each) => each.includes('Off') && !each.includes('Reachable'));
    expect(states).toEqual([['Off', 'On', 'Input HDMI 1']]);
  });

  it('edits an If step that came in a branch', async () => {
    const outer = { ...stored, else: [stored] };
    const state = list([outer]);
    const inner = screen.getAllByRole('combobox', { name: 'If the state is not known' })[1]!;
    await userEvent.selectOptions(inner, 'then');
    expect(state.steps).toEqual([{ ...outer, else: [{ ...stored, on_unknown: 'then' }] }]);
    expect(button('Delete step 1.1.1')).toBeInTheDocument();
  });
});
