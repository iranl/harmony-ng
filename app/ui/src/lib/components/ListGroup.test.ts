import { createRawSnippet } from 'svelte';
import { render, screen } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import ListGroup from './ListGroup.svelte';

const rows = createRawSnippet(() => ({
  render: () => '<li>First row</li>',
}));

describe('ListGroup', () => {
  it('renders its rows inside a named list', () => {
    render(ListGroup, { props: { label: 'Settings', children: rows } });

    const list = screen.getByRole('list', { name: 'Settings' });
    expect(list).toBeInTheDocument();
    expect(screen.getByText('First row')).toBeInTheDocument();
  });

  it('accepts an id', () => {
    const { container } = render(ListGroup, {
      props: { label: 'Settings', id: 'settings-list', children: rows },
    });

    expect(container.firstElementChild).toHaveAttribute('id', 'settings-list');
  });
});
