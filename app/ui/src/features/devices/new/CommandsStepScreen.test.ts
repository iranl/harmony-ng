import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { routerContext } from '../../../lib/router/context';
import { createRouter } from '../../../lib/router/router.svelte';
import type { Device } from '../../../lib/services/types';
import { devicesTab } from '../../../test/harness/devices-tab.svelte';
import CommandsStepScreen from './CommandsStepScreen.svelte';

const tv: Device = { id: '7', name: 'Living TV', type: 'IR', commands: [] };

function open(start = 'type', id = '7') {
  const router = createRouter();
  const navigate = vi.spyOn(router, 'navigate').mockResolvedValue();
  render(CommandsStepScreen, {
    context: routerContext(router),
    props: { params: { start, id }, inventory: devicesTab([tv]).inventory },
  });
  return { navigate };
}

const steps = async () =>
  within(await screen.findByRole('navigation', { name: 'Wizard steps' })).getAllByRole('button');

afterEach(() => vi.restoreAllMocks());

describe('CommandsStepScreen', () => {
  it('is the last step, the ones that made the device closed', async () => {
    open();
    const [type, details, icon, commands] = await steps();
    expect(screen.getByText('Step 4 of 4')).toBeInTheDocument();
    expect(commands).toHaveAttribute('aria-current', 'step');
    for (const step of [type, details, icon]) expect(step).toBeDisabled();
    expect(screen.getByText(/^Living TV is created\./)).toBeInTheDocument();
  });

  it('names the steps of a template', async () => {
    open('template');
    expect((await steps()).map((step) => step.textContent)).toEqual([
      'Type',
      'Template',
      'Setup',
      'Commands',
    ]);
  });

  it('opens a creator over the Commands tab, which takes the wizard’s place', async () => {
    const { navigate } = open();
    await userEvent.click(await screen.findByRole('button', { name: /^Paste a code/ }));
    expect(navigate.mock.calls).toEqual([
      ['/devices/7/commands', { replace: true }],
      ['/devices/7/commands/add/ir/paste'],
    ]);
  });

  it('leaves for the Commands tab on Later', async () => {
    const { navigate } = open();
    await userEvent.click(await screen.findByRole('button', { name: 'Later' }));
    expect(navigate.mock.calls).toEqual([['/devices/7/commands', { replace: true }]]);
  });

  it('says so for a device the Hub does not have', async () => {
    open('type', 'gone');
    expect(await screen.findByText('This device is not on the Hub.')).toBeInTheDocument();
  });
});
