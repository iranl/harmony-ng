import { render, screen, within } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import AboutSection from './AboutSection.svelte';

describe('AboutSection', () => {
  it('shows the app’s release, the licences of what it bundles and where to get help', () => {
    render(AboutSection);
    const about = within(screen.getByRole('list', { name: 'About' }));

    expect(about.getByText('Version').closest('li')).toHaveTextContent(__APP_VERSION__);
    const licences = about.getByRole('link', { name: /^Licences/ });
    // Written next to the app by the build (vite.config.ts), so it works offline too.
    expect(licences).toHaveAttribute('href', 'licenses.txt');
    expect(licences).toHaveAttribute('target', '_blank');
    const support = about.getByRole('link', { name: /^Support/ });
    expect(support).toHaveAttribute('href', 'https://github.com/iranl/harmony-ng');
    expect(support).toHaveAttribute('target', '_blank');
  });
});
