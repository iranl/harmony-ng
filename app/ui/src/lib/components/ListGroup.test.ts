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

  it('is named by the section label above it', () => {
    const heading = document.createElement('h2');
    heading.id = 'hubs-label';
    heading.textContent = 'Hubs';
    document.body.append(heading);

    render(ListGroup, { props: { label: 'Ignored', labelledby: 'hubs-label', children: rows } });

    expect(screen.getByRole('list', { name: 'Hubs' })).not.toHaveAttribute('aria-label');
    heading.remove();
  });
});
