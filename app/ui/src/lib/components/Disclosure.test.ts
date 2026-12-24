import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createRawSnippet } from 'svelte';
import { describe, expect, it } from 'vitest';
import Disclosure from './Disclosure.svelte';

const children = createRawSnippet(() => ({ render: () => '<p>Folded text</p>' }));

describe('Disclosure', () => {
  it('keeps its content folded until the title is pressed', async () => {
    render(Disclosure, { title: 'Routes', children });
    const details = screen.getByText('Routes').closest('details')!;
    expect(details.open).toBe(false);
    await userEvent.click(screen.getByText('Routes'));
    expect(details.open).toBe(true);
    expect(screen.getByText('Folded text')).toBeVisible();
  });

  it('stays unfolded when its title changes', async () => {
    const { rerender } = render(Disclosure, { title: 'Routes', children });
    await userEvent.click(screen.getByText('Routes'));
    await rerender({ title: 'Two routes' });
    expect(screen.getByText('Two routes').closest('details')!.open).toBe(true);
  });

  it('can start open', () => {
    render(Disclosure, { title: 'Routes', open: true, children });
    expect(screen.getByText('Routes').closest('details')!.open).toBe(true);
  });
});
