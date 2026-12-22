import { createRawSnippet } from 'svelte';
import { render, screen } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import EmptyState from './EmptyState.svelte';

const icon = createRawSnippet(() => ({
  render: () => '<svg data-testid="empty-icon" aria-hidden="true"></svg>',
}));

const action = createRawSnippet(() => ({
  render: () => '<button type="button">Add your first device</button>',
}));

describe('EmptyState', () => {
  it('shows its icon, one sentence and one action', () => {
    render(EmptyState, {
      props: {
        icon,
        message: 'No devices yet. Add one to start building activities.',
        action,
      },
    });

    expect(screen.getByTestId('empty-icon')).toBeInTheDocument();
    expect(
      screen.getByText('No devices yet. Add one to start building activities.'),
    ).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Add your first device' })).toBeInTheDocument();
  });

  it('works without an icon', () => {
    render(EmptyState, { props: { message: 'Nothing here yet.', action } });

    expect(screen.getByText('Nothing here yet.')).toBeInTheDocument();
  });

  it('works without an action', () => {
    render(EmptyState, { props: { icon, message: 'Nothing here yet.' } });

    expect(screen.getByText('Nothing here yet.')).toBeInTheDocument();
    expect(screen.queryByRole('button')).toBeNull();
  });

  it('hides its icon from assistive technology', () => {
    render(EmptyState, { props: { icon, message: 'Nothing here yet.', action } });

    expect(screen.getByTestId('empty-icon').parentElement).toHaveAttribute('aria-hidden', 'true');
  });
});
