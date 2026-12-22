import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { appHubHttp } from '../../../lib/services/app-hub';
import AboutSection from './AboutSection.svelte';

const LICENCES = 'svelte\nMIT License\nCopyright (c) Svelte contributors';

describe('AboutSection', () => {
  it('shows the app’s release and links to the repository for help', () => {
    render(AboutSection, { readLicences: vi.fn(async () => LICENCES) });
    const about = within(screen.getByRole('list', { name: 'About' }));

    expect(about.getByText('Version').closest('li')).toHaveTextContent(__APP_VERSION__);
    const support = about.getByRole('link', { name: /^Support/ });
    expect(support).toHaveAttribute('href', 'https://github.com/Harmony-NG/harmony-ng');
    expect(support).toHaveAttribute('target', '_blank');
  });

  it('credits the design the app is based on, with a link to its repository', () => {
    render(AboutSection, { readLicences: vi.fn(async () => LICENCES) });
    const credit = screen.getByRole('link', { name: /^Design based on Melodious/ });
    expect(credit).toHaveTextContent('github.com/schlambos/harmony-hub-control');
    expect(credit).toHaveAttribute('href', 'https://github.com/schlambos/harmony-hub-control');
    expect(credit).toHaveAttribute('target', '_blank');
  });

  it('links to the legacy web UI of the active Hub, the page’s own by default', () => {
    const { unmount } = render(AboutSection, { readLicences: vi.fn(async () => LICENCES) });
    const legacy = screen.getByRole('link', { name: /^Legacy web UI/ });
    expect(legacy).toHaveAttribute('href', '/index.html');
    expect(legacy).toHaveAttribute('target', '_blank');
    unmount();

    appHubHttp.setBaseUrl('http://hub.local:8089/');
    try {
      render(AboutSection, { readLicences: vi.fn(async () => LICENCES) });
      expect(screen.getByRole('link', { name: /^Legacy web UI/ })).toHaveAttribute(
        'href',
        'http://hub.local:8089/index.html',
      );
    } finally {
      appHubHttp.setBaseUrl('');
    }
  });

  it('shows the licences of what the app bundles in the app, read once', async () => {
    const readLicences = vi.fn(async () => LICENCES);
    render(AboutSection, { readLicences });

    await userEvent.click(screen.getByRole('button', { name: /^Licences/ }));
    const sheet = screen.getByRole('dialog', { name: 'Licences' });
    expect(await within(sheet).findByText(/Copyright \(c\) Svelte contributors/)).toBeVisible();

    await userEvent.click(within(sheet).getByRole('button', { name: 'Close' }));
    expect(screen.queryByRole('dialog')).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: /^Licences/ }));
    expect(await screen.findByText(/MIT License/)).toBeVisible();
    expect(readLicences).toHaveBeenCalledTimes(1);
  });

  it('says why the licences could not be read, and reads them again on Retry', async () => {
    let answer: (text: string) => void = () => {};
    const readLicences = vi
      .fn<() => Promise<string>>()
      .mockRejectedValueOnce(new Error('HTTP 404'))
      .mockImplementationOnce(() => new Promise((resolve) => (answer = resolve)));
    render(AboutSection, { readLicences });

    await userEvent.click(screen.getByRole('button', { name: /^Licences/ }));
    expect(
      await screen.findByText('The licences could not be loaded: HTTP 404'),
    ).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));
    expect(screen.getByRole('status')).toHaveTextContent('Loading the licences…');
    expect(screen.queryByRole('alert')).toBeNull();
    answer(LICENCES);

    expect(await screen.findByText(/MIT License/)).toBeVisible();
  });

  it('reads licenses.txt next to the app, whatever type the server gives it', async () => {
    const fetch = vi
      .spyOn(globalThis, 'fetch')
      .mockResolvedValueOnce(new Response('', { status: 404 }))
      .mockResolvedValueOnce(
        new Response(LICENCES, { headers: { 'Content-Type': 'application/octet-stream' } }),
      );
    render(AboutSection);

    await userEvent.click(screen.getByRole('button', { name: /^Licences/ }));
    expect(
      await screen.findByText('The licences could not be loaded: HTTP 404'),
    ).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));

    expect(await screen.findByText(/MIT License/)).toBeVisible();
    expect(fetch).toHaveBeenCalledWith('licenses.txt');
    fetch.mockRestore();
  });
});
