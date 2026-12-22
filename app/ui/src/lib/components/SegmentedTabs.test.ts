import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import SegmentedTabs from './SegmentedTabs.svelte';
import { segmentTabId } from './segmented-tabs';

const segments = [
  { id: 'all', label: 'All' },
  { id: 'running', label: 'Running' },
  { id: 'stopped', label: 'Stopped' },
];

afterEach(() => {
  document.body.innerHTML = '';
});

describe('SegmentedTabs', () => {
  it('exposes a named tab list with the selected tab marked', () => {
    render(SegmentedTabs, {
      label: 'Activity filter',
      segments,
      selected: 'running',
      onselect: vi.fn(),
    });

    expect(screen.getByRole('tablist', { name: 'Activity filter' })).toBeInTheDocument();
    expect(screen.getByRole('tab', { name: 'Running' })).toHaveAttribute('aria-selected', 'true');
    expect(screen.getByRole('tab', { name: 'All' })).toHaveAttribute('aria-selected', 'false');
  });

  it('points each tab at the panel it controls', () => {
    render(SegmentedTabs, {
      label: 'Activity filter',
      segments,
      selected: 'all',
      onselect: vi.fn(),
      id: 'activity',
      panelId: (segmentId) => `activity-panel-${segmentId}`,
    });

    const running = screen.getByRole('tab', { name: 'Running' });
    expect(running).toHaveAttribute('id', 'activity-tab-running');
    expect(running).toHaveAttribute('aria-controls', 'activity-panel-running');

    const panel = document.createElement('div');
    panel.setAttribute('role', 'tabpanel');
    panel.setAttribute('aria-labelledby', segmentTabId('activity', 'running'));
    expect(panel.getAttribute('aria-labelledby')).toBe(running.id);
  });

  it('selects a segment on click', async () => {
    const onselect = vi.fn();
    render(SegmentedTabs, {
      label: 'Activity filter',
      segments,
      selected: 'all',
      onselect,
    });

    await userEvent.setup().click(screen.getByRole('tab', { name: 'Stopped' }));

    expect(onselect).toHaveBeenCalledWith('stopped');
  });

  it('moves with the arrow keys, Home and End', async () => {
    const onselect = vi.fn();
    render(SegmentedTabs, {
      label: 'Activity filter',
      segments,
      selected: 'all',
      onselect,
    });
    const user = userEvent.setup();
    screen.getByRole('tab', { name: 'All' }).focus();

    await user.keyboard('{ArrowRight}');
    expect(onselect).toHaveBeenLastCalledWith('running');
    expect(screen.getByRole('tab', { name: 'Running' })).toHaveFocus();

    await user.keyboard('{ArrowLeft}');
    expect(onselect).toHaveBeenLastCalledWith('all');

    await user.keyboard('{End}');
    expect(onselect).toHaveBeenLastCalledWith('stopped');

    await user.keyboard('{Home}');
    expect(onselect).toHaveBeenLastCalledWith('all');
  });

  it('wraps around at both ends', async () => {
    const onselect = vi.fn();
    render(SegmentedTabs, {
      label: 'Activity filter',
      segments,
      selected: 'all',
      onselect,
    });
    const user = userEvent.setup();
    screen.getByRole('tab', { name: 'All' }).focus();

    await user.keyboard('{ArrowLeft}');
    expect(onselect).toHaveBeenLastCalledWith('stopped');

    await user.keyboard('{ArrowRight}');
    expect(onselect).toHaveBeenLastCalledWith('all');
  });

  it('skips disabled segments', async () => {
    const onselect = vi.fn();
    render(SegmentedTabs, {
      label: 'Activity filter',
      segments: [
        { id: 'all', label: 'All' },
        { id: 'running', label: 'Running', disabled: true },
        { id: 'stopped', label: 'Stopped' },
      ],
      selected: 'all',
      onselect,
    });
    const user = userEvent.setup();
    screen.getByRole('tab', { name: 'All' }).focus();

    await user.keyboard('{ArrowRight}');

    expect(onselect).toHaveBeenLastCalledWith('stopped');
    expect(screen.getByRole('tab', { name: 'Running' })).toBeDisabled();
  });

  it('moves between segments whose ids need escaping', async () => {
    const user = userEvent.setup();
    const onselect = vi.fn();
    const odd = [
      { id: 'say "hi"', label: 'Quote' },
      { id: 'two words', label: 'Space' },
    ];
    render(SegmentedTabs, {
      props: { label: 'Odd', segments: odd, selected: odd[0]!.id, onselect },
    });

    await user.click(screen.getByRole('tab', { name: 'Quote' }));
    await user.keyboard('{ArrowRight}');

    expect(onselect).toHaveBeenLastCalledWith('two words');
    const space = screen.getByRole('tab', { name: 'Space' });
    expect(space).toHaveFocus();
    expect(space.id).not.toMatch(/\s/);
  });
});
