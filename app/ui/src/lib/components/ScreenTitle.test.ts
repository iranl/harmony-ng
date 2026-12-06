import { createRawSnippet } from 'svelte';
import { render, screen } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import ScreenTitle from './ScreenTitle.svelte';

const action = createRawSnippet(() => ({
  render: () => '<button type="button">Add device</button>',
}));

describe('ScreenTitle', () => {
  it('renders the screen heading', () => {
    render(ScreenTitle, { props: { title: 'Activities' } });

    expect(screen.getByRole('heading', { level: 1, name: 'Activities' })).toBeInTheDocument();
  });

  it('lets the shell move the focus to the heading after a navigation', () => {
    render(ScreenTitle, { props: { title: 'Activities' } });

    const heading = screen.getByRole('heading', { level: 1, name: 'Activities' });
    heading.focus();

    expect(heading).toHaveFocus();
  });

  it('shows a subtitle and a status dot with its word', () => {
    render(ScreenTitle, {
      props: { title: 'Remote', subtitle: 'What do you want to do?', statusLabel: 'Connected' },
    });

    expect(screen.getByText('What do you want to do?')).toBeInTheDocument();
    expect(screen.getByText('Connected')).toBeInTheDocument();
  });

  it('renders the optional action snippet', () => {
    render(ScreenTitle, { props: { title: 'Devices', action } });

    expect(screen.getByRole('button', { name: 'Add device' })).toBeInTheDocument();
  });
});
