import { fireEvent, render, screen } from '@testing-library/svelte';
import { tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import { LocalStorageStore } from '../../lib/services/storage';
import { kernelPackageState } from '../../lib/services/kernelPackages';
import type { KernelPackagesStatus } from '../../lib/services/types';
import { HubUpdate } from '../update/hub-update.svelte';
import KernelPackagesPanel from './KernelPackagesPanel.svelte';

function status(extra: Partial<KernelPackagesStatus> = {}, wifi = {}): KernelPackagesStatus {
  return {
    ok: true,
    build: '0123456789abcdef',
    busy: false,
    message: '',
    packages: [
      { name: 'usb-storage', installed: true, needed: false },
      { name: 'usb-wifi', installed: false, needed: false, ...wifi },
    ],
    ...extra,
  };
}

function fakeHttp(answers: (KernelPackagesStatus | Error)[]) {
  const posts: { path: string; body: unknown }[] = [];
  const http = {
    get: vi.fn(async () => {
      const next = answers.length > 1 ? answers.shift()! : answers[0]!;
      if (next instanceof Error) throw next;
      return next;
    }),
    post: vi.fn(async (path: string, body: unknown) => {
      posts.push({ path, body });
      return { ok: true };
    }),
  };
  return { http: http as unknown as HubHttpClient, posts };
}

async function settle(): Promise<void> {
  for (let i = 0; i < 5; i++) {
    await Promise.resolve();
    await tick();
  }
}

afterEach(() => {
  document.body.innerHTML = '';
});

describe('kernelPackageState', () => {
  it('names what a row shows', () => {
    const wifi = { name: 'usb-wifi', installed: false, needed: false };
    expect(kernelPackageState(status(), wifi)).toBe('missing');
    expect(kernelPackageState(status({ busy: true }), wifi)).toBe('installing');
    expect(kernelPackageState(status({ update_required: true, failed: true }), wifi)).toBe(
      'update',
    );
    expect(kernelPackageState(status(), { ...wifi, needed: true })).toBe('needed');
    expect(kernelPackageState(status(), { ...wifi, installed: true })).toBe('installed');
    expect(kernelPackageState(status(), { ...wifi, installed: true, restart_needed: true })).toBe(
      'restart',
    );
  });
});

describe('KernelPackagesPanel', () => {
  it('shows nothing for a Hub without packages', async () => {
    const { http } = fakeHttp([new Error('404')]);
    render(KernelPackagesPanel, { names: ['usb-wifi'], http });
    await settle();
    expect(screen.queryByText('Drivers')).toBeNull();
    const none = fakeHttp([status({ build: '', packages: [] })]);
    render(KernelPackagesPanel, { names: ['usb-wifi'], http: none.http });
    await settle();
    expect(screen.queryByText('Drivers')).toBeNull();
  });

  it('an adapter without its drivers: Install sends the install', async () => {
    const { http, posts } = fakeHttp([
      status({}, { needed: true, reason: 'adapter', driver: 'rtw88_8822bu' }),
      status({}, { installed: true, restart_needed: true }),
    ]);
    render(KernelPackagesPanel, { names: ['usb-wifi'], http });
    await settle();
    expect(screen.getByText(/rtw88_8822bu/)).toBeInTheDocument();
    await fireEvent.click(screen.getByRole('button', { name: 'Install USB Wi-Fi adapter' }));
    await settle();
    expect(posts).toEqual([
      { path: '/api/kernel-packages', body: { action: 'install', name: 'usb-wifi' } },
    ]);
    expect(screen.getByText(/restart the Hub/)).toBeInTheDocument();
  });

  it('drivers of a newer system: Update points to the Updates screen, the packages follow the install', async () => {
    const { http, posts } = fakeHttp([status({ failed: true, update_required: true })]);
    const update = new HubUpdate(http, new LocalStorageStore(null), { show: vi.fn() });
    render(KernelPackagesPanel, { names: ['usb-storage', 'usb-wifi'], http, update });
    await settle();
    expect(screen.getByText('Installed')).toBeInTheDocument();

    expect(screen.getByRole('link', { name: 'Update the Hub USB Wi-Fi adapter' })).toHaveAttribute(
      'href',
      '#/settings/updates',
    );
    expect(posts).toEqual([]);

    // The Updates screen installs it.
    vi.mocked(http.get).mockResolvedValueOnce({ update_state: 'idle', current_version: '4.0.0' });
    await update.read();
    void update.install();
    await settle();
    expect(posts).toEqual([{ path: '/api/update-apply', body: {} }]);

    // The restarted Hub runs another version: the follow ends and the packages are read again.
    const reads = vi.mocked(http.get).mock.calls.length;
    vi.mocked(http.get).mockResolvedValueOnce({ update_state: 'idle', current_version: '4.1.0' });
    await update.read();
    await settle();
    expect(vi.mocked(http.get).mock.calls.length).toBe(reads + 2);
    expect(vi.mocked(http.get).mock.calls.at(-1)?.[0]).toBe('/api/kernel-packages');
  });

  it('Remove for an installed package that nothing uses, and why it was refused', async () => {
    const pkgs = (used: boolean) => [{ name: 'usb-storage', installed: true, needed: false, used }];
    const { http, posts } = fakeHttp([
      status({ packages: pkgs(false) }),
      status({
        packages: pkgs(false),
        failed: true,
        message: '[-] The usb-storage package is in use (uas is loaded)',
      }),
    ]);
    render(KernelPackagesPanel, { names: ['usb-storage'], http });
    await settle();
    await fireEvent.click(screen.getByRole('button', { name: 'Remove USB storage' }));
    await settle();
    expect(posts).toEqual([
      { path: '/api/kernel-packages', body: { action: 'remove', name: 'usb-storage' } },
    ]);
    expect(screen.getByText(/uas is loaded/)).toBeInTheDocument();
    document.body.innerHTML = '';
    render(KernelPackagesPanel, {
      names: ['usb-storage'],
      http: fakeHttp([status({ packages: pkgs(true) })]).http,
    });
    await settle();
    expect(screen.queryByRole('button', { name: 'Remove USB storage' })).toBeNull();
  });

  it('polls while an install runs', async () => {
    vi.useFakeTimers();
    try {
      const { http } = fakeHttp([status({ busy: true }), status({}, { installed: true })]);
      render(KernelPackagesPanel, { names: ['usb-wifi'], http, pollMs: 50 });
      await settle();
      expect(screen.getByText(/Installing/)).toBeInTheDocument();
      await vi.advanceTimersByTimeAsync(60);
      await settle();
      expect(screen.getByText('Installed')).toBeInTheDocument();
    } finally {
      vi.useRealTimers();
    }
  });

  it('asks again when the first request after Install fails', async () => {
    vi.useFakeTimers();
    try {
      const { http, posts } = fakeHttp([
        status(),
        new Error('Cannot reach the Hub'),
        status({ busy: true }),
        status({}, { installed: true }),
      ]);
      render(KernelPackagesPanel, { names: ['usb-wifi'], http, pollMs: 50 });
      await settle();
      await fireEvent.click(screen.getByRole('button', { name: /^Install/ }));
      await settle();
      expect(posts).toHaveLength(1);
      expect(screen.getByRole('button', { name: /^Install/ })).toBeInTheDocument();
      await vi.advanceTimersByTimeAsync(60);
      await settle();
      expect(screen.getByText(/Installing/)).toBeInTheDocument();
      await vi.advanceTimersByTimeAsync(60);
      await settle();
      expect(screen.getByText('Installed')).toBeInTheDocument();
    } finally {
      vi.useRealTimers();
    }
  });

  it('stops when the page is left while a request that fails is on its way', async () => {
    vi.useFakeTimers();
    try {
      const { http } = fakeHttp([status({ busy: true })]);
      const { unmount } = render(KernelPackagesPanel, { names: ['usb-wifi'], http, pollMs: 50 });
      await settle();
      const get = vi.mocked(http.get);
      get.mockImplementation(async () => {
        await new Promise((resolve) => setTimeout(resolve, 20));
        throw new Error('Cannot reach the Hub');
      });
      await vi.advanceTimersByTimeAsync(60);
      expect(get).toHaveBeenCalledTimes(2);
      unmount();
      await vi.advanceTimersByTimeAsync(1000);
      expect(get).toHaveBeenCalledTimes(2);
    } finally {
      vi.useRealTimers();
    }
  });

  it('keeps polling an install after one failed request', async () => {
    vi.useFakeTimers();
    try {
      const { http } = fakeHttp([
        status({ busy: true }),
        new Error('Cannot reach the Hub'),
        status({}, { installed: true }),
      ]);
      render(KernelPackagesPanel, { names: ['usb-wifi'], http, pollMs: 50 });
      await settle();
      await vi.advanceTimersByTimeAsync(60);
      await settle();
      expect(screen.getByText(/Installing/)).toBeInTheDocument();
      await vi.advanceTimersByTimeAsync(60);
      await settle();
      expect(screen.getByText('Installed')).toBeInTheDocument();
    } finally {
      vi.useRealTimers();
    }
  });

  it('stops asking once the install has ended', async () => {
    vi.useFakeTimers();
    try {
      const { http } = fakeHttp([status(), status({}, { installed: true })]);
      render(KernelPackagesPanel, { names: ['usb-wifi'], http, pollMs: 50 });
      await settle();
      await fireEvent.click(screen.getByRole('button', { name: /^Install/ }));
      await settle();
      expect(screen.getByText('Installed')).toBeInTheDocument();
      await vi.advanceTimersByTimeAsync(1000);
      expect(http.get).toHaveBeenCalledTimes(2);
    } finally {
      vi.useRealTimers();
    }
  });

  it('forgets the packages when the Hub no longer knows them', async () => {
    vi.useFakeTimers();
    try {
      const { http } = fakeHttp([
        status({ busy: true }),
        new HubError('http', 'Not found', { status: 404 }),
      ]);
      render(KernelPackagesPanel, { names: ['usb-wifi'], http, pollMs: 50 });
      await settle();
      await vi.advanceTimersByTimeAsync(1000);
      await settle();
      expect(http.get).toHaveBeenCalledTimes(2);
      expect(screen.queryByText('Drivers')).toBeNull();
    } finally {
      vi.useRealTimers();
    }
  });
});
