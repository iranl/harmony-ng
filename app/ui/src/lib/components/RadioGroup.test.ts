import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import RadioGroup from './RadioGroup.svelte';

const options = [
  { value: 'living', label: 'Living room' },
  { value: 'bedroom', label: 'Bedroom' },
  { value: 'office', label: 'Office' },
];

describe('RadioGroup', () => {
  it('renders a named group of radio rows', () => {
    render(RadioGroup, { props: { label: 'Default room', options, value: 'living' } });

    expect(screen.getByRole('radiogroup', { name: 'Default room' })).toBeInTheDocument();
    expect(screen.getAllByRole('radio')).toHaveLength(3);
    expect(screen.getByRole('radio', { name: 'Living room' })).toBeChecked();
  });

  it('selects a row when it is clicked', async () => {
    const user = userEvent.setup();
    const onchange = vi.fn();

    render(RadioGroup, { props: { label: 'Default room', options, value: 'living', onchange } });

    await user.click(screen.getByRole('radio', { name: 'Bedroom' }));

    expect(screen.getByRole('radio', { name: 'Bedroom' })).toBeChecked();
    expect(onchange).toHaveBeenCalledWith('bedroom');
  });

  it('moves between rows with the arrow keys', async () => {
    const user = userEvent.setup();

    render(RadioGroup, { props: { label: 'Default room', options, value: 'living' } });

    const first = screen.getByRole('radio', { name: 'Living room' });
    await user.click(first);
    await user.keyboard('{ArrowDown}');

    const second = screen.getByRole('radio', { name: 'Bedroom' });
    expect(second).toBeChecked();
    expect(second).toHaveFocus();

    await user.keyboard('{ArrowUp}');
    expect(first).toBeChecked();

    await user.keyboard('{End}');
    expect(screen.getByRole('radio', { name: 'Office' })).toBeChecked();
  });

  it('skips disabled options with the arrow keys', async () => {
    const user = userEvent.setup();

    render(RadioGroup, {
      props: {
        label: 'Default room',
        options: [options[0], { ...options[1], disabled: true }, options[2]],
        value: 'living',
      },
    });

    await user.click(screen.getByRole('radio', { name: 'Living room' }));
    await user.keyboard('{ArrowDown}');

    expect(screen.getByRole('radio', { name: 'Office' })).toBeChecked();
  });

  it('disables every row when the group is disabled', () => {
    render(RadioGroup, {
      props: { label: 'Default room', options, value: 'living', disabled: true },
    });

    for (const radio of screen.getAllByRole('radio')) {
      expect(radio).toBeDisabled();
    }
  });

  it('describes a row when it has a description', () => {
    render(RadioGroup, {
      props: {
        label: 'Default room',
        options: [{ value: 'living', label: 'Living room', description: 'TV and lights' }],
      },
    });

    expect(screen.getByRole('radio', { name: /Living room/ })).toHaveAccessibleDescription(
      'TV and lights',
    );
  });

  it('wraps from the first row to the last with ArrowUp', async () => {
    const user = userEvent.setup();

    render(RadioGroup, { props: { label: 'Default room', options, value: 'living' } });

    await user.click(screen.getByRole('radio', { name: 'Living room' }));
    await user.keyboard('{ArrowUp}');

    expect(screen.getByRole('radio', { name: 'Office' })).toBeChecked();
    expect(screen.getByRole('radio', { name: 'Office' })).toHaveFocus();
  });
});
