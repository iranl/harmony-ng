import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { setLocale } from '../i18n/index.svelte';
import Stepper from './Stepper.svelte';

const labels = {
  label: 'Delay',
  decrementLabel: 'Decrease delay',
  incrementLabel: 'Increase delay',
};

describe('Stepper', () => {
  it('steps up and down by the step, around a typed number', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();

    render(Stepper, {
      props: { ...labels, value: 10, min: 0, max: 20, step: 2, onchange },
    });

    const input = screen.getByRole('spinbutton', { name: 'Delay' });
    expect(input).toHaveValue(10);

    await user.click(screen.getByRole('button', { name: 'Increase delay' }));
    expect(input).toHaveValue(12);
    expect(onchange).toHaveBeenLastCalledWith(12);

    await user.click(screen.getByRole('button', { name: 'Decrease delay' }));
    expect(input).toHaveValue(10);
  });

  it('turns the buttons off at the bounds', () => {
    const { unmount } = render(Stepper, { props: { ...labels, value: 0, min: 0, max: 20 } });

    const off = 'aria-disabled';
    expect(screen.getByRole('button', { name: 'Decrease delay' })).toHaveAttribute(off, 'true');
    expect(screen.getByRole('button', { name: 'Increase delay' })).not.toHaveAttribute(off);

    unmount();

    render(Stepper, { props: { ...labels, value: 20, min: 0, max: 20 } });
    expect(screen.getByRole('button', { name: 'Decrease delay' })).not.toHaveAttribute(off);
    expect(screen.getByRole('button', { name: 'Increase delay' })).toHaveAttribute(off, 'true');
  });

  it('names its buttons in the language picked while it is on screen', async () => {
    render(Stepper, { props: { label: 'Wait (ms)' } });
    try {
      await setLocale('fr');
      expect(await screen.findByRole('button', { name: /^Moins/ })).toBeInTheDocument();
      expect(screen.getByRole('button', { name: /^Plus/ })).toBeInTheDocument();
    } finally {
      await setLocale('en');
    }
  });

  it('says the new value, and keeps the focus on the button that reached the limit', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();
    const { container } = render(Stepper, { props: { label: 'Wait (ms)', value: 1, onchange } });
    const less = screen.getByRole('button', { name: 'Less: Wait (ms)' });
    expect(screen.getByRole('button', { name: 'More: Wait (ms)' })).toBeInTheDocument();
    const said = container.querySelector('[aria-live="polite"]');
    expect(said).toHaveTextContent('');

    less.focus();
    await user.keyboard('{Enter}');
    expect(said).toHaveTextContent('0');
    await user.keyboard('{Enter}');
    expect(onchange).toHaveBeenCalledExactlyOnceWith(0);
    expect(less).toHaveFocus();

    await user.tab();
    expect(said).toHaveTextContent('');
  });

  it('clamps and snaps a typed value on blur', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();

    render(Stepper, {
      props: { ...labels, value: 10, min: 0, max: 20, step: 2, onchange },
    });

    const input = screen.getByRole('spinbutton', { name: 'Delay' });
    await user.clear(input);
    await user.type(input, '99');
    await user.tab();

    expect(input).toHaveValue(20);
    expect(onchange).toHaveBeenLastCalledWith(20);
  });

  it('commits a typed value on Enter', async () => {
    const user = userEvent.setup();

    render(Stepper, { props: { ...labels, value: 0, min: 0, max: 20, step: 2 } });

    const input = screen.getByRole('spinbutton', { name: 'Delay' });
    await user.clear(input);
    await user.type(input, '7{Enter}');

    expect(input).toHaveValue(8);
  });

  it('disables the whole control', () => {
    render(Stepper, { props: { ...labels, value: 5, disabled: true } });

    expect(screen.getByRole('spinbutton', { name: 'Delay' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Decrease delay' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Increase delay' })).toBeDisabled();
  });

  it('is reachable with the keyboard', async () => {
    const user = userEvent.setup();

    render(Stepper, { props: { ...labels, value: 5 } });

    await user.tab();
    expect(screen.getByRole('button', { name: 'Decrease delay' })).toHaveFocus();

    await user.tab();
    expect(screen.getByRole('spinbutton', { name: 'Delay' })).toHaveFocus();
  });

  it('keeps the value and reports nothing when the field is cleared and left', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();
    render(Stepper, { props: { ...labels, value: 30, min: 10, max: 120, step: 5, onchange } });

    const input = screen.getByRole('spinbutton', { name: 'Delay' });
    await user.clear(input);
    await user.tab();

    expect(input).toHaveValue(30);
    expect(onchange).not.toHaveBeenCalled();
  });

  it('steps from the last value when the field is cleared', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();
    render(Stepper, { props: { ...labels, value: 30, min: 0, max: 120, step: 5, onchange } });

    await user.clear(screen.getByRole('spinbutton', { name: 'Delay' }));
    await user.click(screen.getByRole('button', { name: 'Increase delay' }));

    expect(onchange).toHaveBeenCalledExactlyOnceWith(35);
  });

  it('does not report a typed value equal to the current one', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();
    render(Stepper, { props: { ...labels, value: 10, onchange } });

    const input = screen.getByRole('spinbutton', { name: 'Delay' });
    await user.clear(input);
    await user.type(input, '10{Enter}');

    expect(onchange).not.toHaveBeenCalled();
  });

  it('steps by 1 when the step is not positive', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();
    render(Stepper, { props: { ...labels, value: 3, step: 0, onchange } });

    await user.click(screen.getByRole('button', { name: 'Increase delay' }));

    expect(onchange).toHaveBeenCalledExactlyOnceWith(4);
  });

  it.each([
    ['off the step', { value: 1234, step: 100 }, 1234],
    ['above max', { value: 500, max: 120 }, 500],
  ])(
    'leaves a stored value %s untouched when the field is only focused and left',
    async (_case, props, shown) => {
      const user = userEvent.setup();
      const onchange = vi.fn();
      render(Stepper, { props: { ...labels, ...props, onchange } });

      await user.click(screen.getByRole('spinbutton', { name: 'Delay' }));
      await user.tab();

      expect(screen.getByRole('spinbutton', { name: 'Delay' })).toHaveValue(shown);
      expect(onchange).not.toHaveBeenCalled();
    },
  );
});
