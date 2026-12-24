import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import type { ActivityStep, Device } from '../../../lib/services/types';
import { commandStep, switchedStep } from '../sequence';
import SequenceList from './SequenceList.svelte';
import StepRow from './StepRow.svelte';

const player: Device = {
  id: '5',
  name: 'Player',
  type: 'BT',
  commands: [
    { name: 'InputTv', keyCode: 'HID:KEY_TV' },
    { name: 'VolumeUp', keyCode: 'HID:KEY_VOLUMEUP' },
  ],
};
const tv: Device = {
  id: '3',
  name: 'TV',
  type: 'Television',
  commands: ['InputHdmi1', 'Mute', 'PowerToggle'],
};

function row(
  step: ActivityStep,
  props: { rules?: boolean; turnsOff?: boolean; devices?: Device[] } = {},
) {
  const onchange = vi.fn<(step: ActivityStep) => void>();
  render(StepRow, {
    step,
    position: 1,
    count: 1,
    devices: [player, tv],
    rules: true,
    onchange,
    onmove: vi.fn(),
    ondelete: vi.fn(),
    ...props,
  });
  return onchange;
}

const done = () => screen.getByRole('combobox', { name: 'The step is done', hidden: true });
const fails = () => screen.getByRole('combobox', { name: 'If it fails', hidden: true });
const labels = (select: HTMLElement) =>
  within(select)
    .getAllByRole('option', { hidden: true })
    .map((option) => option.textContent);
const summary = () => document.querySelector('summary')?.textContent?.trim();

describe('StepRules', () => {
  it('is folded and offers both choices for a command something confirms', async () => {
    const step = commandStep('5', 'InputTv');
    const onchange = row(step);

    expect(document.querySelector('details')).not.toHaveAttribute('open');
    expect(summary()).toBe('When it is done, and if it fails');
    expect(labels(done())).toEqual(['Once the command is sent', 'Once the device confirms it']);
    expect(labels(fails())).toEqual([
      'Go on with the next step',
      'Send it once more',
      'Stop there',
    ]);

    await userEvent.selectOptions(done(), 'acked');
    expect(onchange).toHaveBeenLastCalledWith({ ...step, complete: 'acked' });
    await userEvent.selectOptions(fails(), 'abort');
    expect(onchange).toHaveBeenLastCalledWith({ ...step, on_fail: 'abort' });
  });

  it('offers only what does something for an infrared command, and says why', () => {
    row(commandStep('3', 'Mute'));
    expect(screen.queryByRole('combobox', { name: 'The step is done', hidden: true })).toBeNull();
    expect(screen.getByText(/^Nothing confirms this command: the Hub only/)).toBeInTheDocument();
    expect(labels(fails())).toEqual(['Go on with the next step', 'Stop there']);
  });

  it('says what was chosen in its line, and that a late refusal needs the confirmation', () => {
    row({ ...commandStep('5', 'InputTv'), on_fail: 'retry' });
    expect(summary()).toBe('Sent again if it fails');
    expect(fails()).toHaveAccessibleDescription(
      /^Sent again after a second\..* A refusal that comes after the step is not noticed/,
    );
  });

  it('says nothing of a late refusal once the step waits for the confirmation', () => {
    row({ ...commandStep('5', 'InputTv'), complete: 'acked', on_fail: 'abort' });
    expect(summary()).toBe('Waits for confirmation · Stops if it fails');
    expect(fails()).toHaveAccessibleDescription(
      'The steps left are not sent, and the Hub stays in the activity it was in.',
    );
  });

  it('says that a power toggle is sent again by the device’s state only', () => {
    const step = { ...commandStep('3', 'PowerToggle'), on_fail: 'retry' };
    row(step, { devices: [{ ...tv, stateSource: 'probe' }] });
    expect(fails()).toHaveAccessibleDescription(/^Sent again only when the device’s state shows/);
  });

  it('offers to send a sequence with a toggle again in the device’s own power steps only', () => {
    const macroSteps = [{ type: 'command' as const, command: 'PowerToggle' }];
    const device: Device = {
      ...tv,
      stateSource: 'probe',
      commands: [...tv.commands, { name: 'Wake up', transport: 'macro', macroSteps }],
    };
    const props = { steps: [commandStep('3', 'Wake up')], devices: [device], rules: true };
    const { unmount } = render(SequenceList, { label: 'Turn on', ...props });
    expect(labels(fails())).not.toContain('Send it once more');
    unmount();
    render(SequenceList, { label: 'Turn on', ...props, switched: false });
    expect(labels(fails())).toContain('Send it once more');
  });

  it('shows a stored rule that does nothing as such, without offering it elsewhere', () => {
    row({ ...commandStep('3', 'Mute'), complete: 'acked', on_fail: 'retry' });
    // The Hub refuses to save it, so the folded line says so.
    expect(summary()).toBe('Nothing confirms this command: choose “Once the command is sent”.');
    expect(done()).toHaveValue('acked');
    expect(done()).toBeInvalid();
    expect(fails()).toHaveValue('retry');
    expect(fails()).toHaveAccessibleDescription(/^The Hub does not send this command twice/);
  });

  it('shows `timed` as the default', () => {
    row({ ...commandStep('5', 'InputTv'), complete: 'timed' });
    expect(done()).toHaveDisplayValue('Once the command is sent');
    expect(labels(done())).toHaveLength(2);
  });

  it('says nothing of a late refusal where nothing confirms the command', () => {
    row({ ...commandStep('3', 'Mute'), on_fail: 'abort' });
    expect(fails()).toHaveAccessibleDescription(
      'The steps left are not sent, and the Hub stays in the activity it was in.',
    );
  });

  it('keeps `ask`, which it does not offer, and a wait for a state its device lost', async () => {
    const step = {
      ...commandStep('5', 'InputTv'),
      complete: 'verified',
      verify: { condition: 'input=TV', timeout_ms: 5000 },
      on_fail: 'ask',
    };
    const onchange = row(step);
    const error = 'The device’s state cannot show this: choose “Once the command is sent”.';
    expect(summary()).toBe(error);
    expect(done()).toHaveDisplayValue('Once the device’s state shows it');
    expect(done()).toBeInvalid();
    expect(done()).toHaveAccessibleDescription(error);
    expect(screen.queryByRole('combobox', { name: 'Its state shows', hidden: true })).toBeNull();
    expect(screen.getByText(/set “Where its state comes from”/)).toBeInTheDocument();
    expect(fails()).toHaveDisplayValue('Ask me');
    expect(fails()).toHaveAccessibleDescription(/^The app cannot ask yet/);
    expect(fails()).not.toHaveAccessibleDescription(/A refusal that comes after the step/);

    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), 'VolumeUp');
    expect(onchange).toHaveBeenLastCalledWith({
      ...commandStep('5', 'VolumeUp'),
      on_fail: 'ask',
    });
  });

  const seen: Device = {
    ...tv,
    stateSource: 'ha',
    inputs: [
      { name: 'HDMI 1', command: 'InputHdmi1' },
      { name: 'Game', command: 'InputGame' },
    ],
  };
  const shows = () => screen.getByRole('combobox', { name: 'Its state shows', hidden: true });
  const seconds = () =>
    screen.getByRole('spinbutton', { name: 'For at most (seconds)', hidden: true });

  it('waits for the state of a device that has a source, the likeliest first', async () => {
    const step = commandStep('3', 'InputHdmi1');
    const onchange = row(step, { devices: [seen] });
    expect(labels(done())).toEqual([
      'Once the command is sent',
      'Once the device’s state shows it',
    ]);
    expect(screen.queryByText(/Where its state comes from/)).toBeNull();
    await userEvent.selectOptions(done(), 'verified');
    expect(onchange).toHaveBeenLastCalledWith({
      ...step,
      complete: 'verified',
      verify: { condition: 'input=HDMI 1' },
    });
  });

  it('edits what the state must show, and for how long', async () => {
    const step = {
      ...commandStep('3', 'InputHdmi1'),
      complete: 'verified',
      verify: { condition: 'input=HDMI 1' },
    };
    const onchange = row(step, { devices: [seen] });
    expect(summary()).toBe('Waits for the state “Input HDMI 1”');
    expect(labels(shows())).toEqual(['Input HDMI 1', 'On', 'Off']);
    expect(seconds()).toHaveValue(15);

    await userEvent.selectOptions(shows(), 'On');
    expect(onchange).toHaveBeenLastCalledWith({ ...step, verify: { condition: 'on' } });
    await userEvent.click(
      screen.getByRole('button', { name: 'More: For at most (seconds)', hidden: true }),
    );
    expect(onchange).toHaveBeenLastCalledWith({
      ...step,
      verify: { condition: 'input=HDMI 1', timeout_ms: 16000 },
    });
  });

  it('starts with Off in a sequence that turns devices off', async () => {
    const onchange = row(commandStep('3', 'PowerToggle'), { devices: [seen], turnsOff: true });
    await userEvent.selectOptions(done(), 'verified');
    expect(onchange.mock.lastCall?.[0].verify).toEqual({ condition: 'off' });
  });

  it('shows a condition the state can no longer show, to be replaced', () => {
    const verify = { condition: 'input=Old name' };
    row({ ...commandStep('3', 'InputHdmi1'), complete: 'verified', verify }, { devices: [seen] });
    expect(summary()).toBe(
      'The device’s state never shows this after this command: choose another one.',
    );
    expect(done()).toBeValid();
    expect(shows()).toBeInvalid();
    expect(shows()).toHaveDisplayValue('Input Old name');
    expect(labels(shows())).toHaveLength(4);
  });

  it('says that a verified toggle needs a longer wait to be sent again', () => {
    const verify = { condition: 'on' };
    const step = { ...commandStep('3', 'PowerToggle'), complete: 'verified', verify };
    row({ ...step, on_fail: 'retry' }, { devices: [seen] });
    expect(fails()).toHaveAccessibleDescription(/wait for more than 45 seconds/);
  });

  it('says why no step waits for the state of a device', () => {
    row(commandStep('3', 'Mute'));
    expect(screen.getByText(/^The Hub does not know this device’s state\./)).toBeInTheDocument();
    row(commandStep('3', 'Mute'), { devices: [{ ...tv, type: 'HomeAssistant' }] });
    expect(screen.getByText(/^Home Assistant gives no state/)).toBeInTheDocument();
  });

  it('shows a rule it does not know by its stored value', () => {
    row({ ...commandStep('5', 'InputTv'), on_fail: 'later' });
    expect(fails()).toHaveDisplayValue('later');
  });

  it('goes back to the default when the new command confirms nothing', async () => {
    const mixed: Device = {
      id: '8',
      name: 'Receiver',
      type: 'Combined',
      transports: ['http', 'ir'],
      commands: [
        { id: 'a', name: 'Play', transport: 'http' },
        { id: 'b', name: 'Play', transport: 'ir' },
      ],
    };
    const step = {
      ...commandStep('8', 'Play'),
      commandId: 'a',
      transport: 'http',
      complete: 'acked',
      on_fail: 'abort',
    };
    const onchange = row(step, { devices: [mixed] });
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Command' }), 'Play [IR]');
    expect(onchange).toHaveBeenLastCalledWith({
      ...commandStep('8', 'Play'),
      commandId: 'b',
      transport: 'ir',
      on_fail: 'abort',
    });
  });

  it('is absent on a Hub without the rules, and until a command is chosen', () => {
    row({ ...commandStep('5', 'InputTv'), complete: 'acked' }, { rules: false });
    expect(document.querySelector('details')).toBeNull();
    row(commandStep('5', ''));
    expect(document.querySelector('details')).toBeNull();
  });

  it('stays unfolded with its step when a step is moved or deleted', async () => {
    render(SequenceList, {
      label: 'Turn on',
      steps: ['InputTv', 'VolumeUp', 'InputTv'].map((name) => commandStep('5', name)),
      devices: [player],
      rules: true,
    });
    const open = () =>
      [...document.querySelectorAll('details')].map((details) => details.hasAttribute('open'));
    await userEvent.click(document.querySelector('summary')!);
    expect(open()).toEqual([true, false, false]);

    const down = screen.getByRole('button', { name: 'Move step 1 down' });
    await userEvent.click(down);
    expect(open()).toEqual([false, true, false]);
    expect(down).toHaveFocus();

    await userEvent.click(screen.getByRole('button', { name: 'Delete step 1' }));
    expect(open()).toEqual([true, false]);
    await userEvent.click(screen.getByRole('button', { name: 'Delete step 1' }));
    await userEvent.click(screen.getByRole('button', { name: 'Add a delay' }));
    expect(open()).toEqual([false]);
  });

  it('says what a stop drops in the background, after the Switched point', () => {
    const step = { ...commandStep('3', 'Mute'), on_fail: 'abort' };
    render(SequenceList, {
      label: 'Turn on',
      steps: [step, switchedStep(), step],
      devices: [tv],
      rules: true,
    });
    const [before, after] = screen.getAllByRole('combobox', { name: 'If it fails', hidden: true });
    expect(before).toHaveAccessibleDescription(/^The steps left are not sent/);
    expect(after).toHaveAccessibleDescription(/^The background steps left are not sent/);
  });
});
