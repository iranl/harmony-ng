import { render, screen } from '@testing-library/svelte';
import { createRawSnippet } from 'svelte';
import { describe, expect, it, vi } from 'vitest';
import WizardFrame from './WizardFrame.svelte';

const html = (markup: string) => createRawSnippet(() => ({ render: () => markup }));

const props = {
  label: 'Steps',
  counter: 'Step 1 of 2',
  steps: [
    { id: 'type', label: 'Type' },
    { id: 'icon', label: 'Icon' },
  ],
  current: 0,
  reachable: 0,
  onselect: vi.fn(),
  question: 'How does the Hub control it?',
  help: 'Pick one.',
  children: html('<p>The step</p>'),
  start: html('<button>Delete</button>'),
  actions: html('<button>Next: Icon</button>'),
};

describe('WizardFrame', () => {
  it('shows the steps, the question and its help, the step, then the bar', () => {
    render(WizardFrame, props);

    expect(screen.getByRole('navigation', { name: 'Steps' })).toHaveTextContent('Step 1 of 2');
    const question = screen.getByRole('heading', { name: 'How does the Hub control it?' });
    expect(question.nextElementSibling).toHaveTextContent('Pick one.');
    const [remove, next] = screen.getAllByRole('button', { name: /Delete|Next/ });
    expect(remove).toHaveTextContent('Delete');
    expect(next).toHaveTextContent('Next: Icon');
    expect(screen.getByText('The step').compareDocumentPosition(next)).toBe(
      Node.DOCUMENT_POSITION_FOLLOWING,
    );
  });

  it('gives the focus to the question of another step, not to the first one', async () => {
    const { rerender } = render(WizardFrame, props);
    expect(document.body).toHaveFocus();
    await rerender({ current: 1, question: 'Which icon?' });
    expect(screen.getByRole('heading', { name: 'Which icon?' })).toHaveFocus();
  });
});
