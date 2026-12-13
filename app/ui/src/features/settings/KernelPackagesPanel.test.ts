import { fireEvent, render, screen } from '@testing-library/svelte';
import { tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import { kernelPackageState } from '../../lib/services/kernelPackages';
import type { KernelPackagesStatus } from '../../lib/services/types';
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
    await fireEvent.click(screen.getByRole('button', { name: 'Install' }));
    await settle();
    expect(posts).toEqual([
      { path: '/api/kernel-packages', body: { action: 'install', name: 'usb-wifi' } },
    ]);
    expect(screen.getByText(/restart the Hub/)).toBeInTheDocument();
  });

  it('drivers of a newer system: one click starts the update', async () => {
    const { http, posts } = fakeHttp([status({ failed: true, update_required: true })]);
    render(KernelPackagesPanel, { names: ['usb-storage', 'usb-wifi'], http });
    await settle();
    expect(screen.getByText('Installed')).toBeInTheDocument();
    await fireEvent.click(screen.getByRole('button', { name: 'Update the Hub' }));
    await settle();
    expect(posts).toEqual([{ path: '/api/update-apply', body: {} }]);
    expect(screen.getByText(/Update started/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Update the Hub' })).toBeDisabled();
  });

  it('follows the update: a restart without answers, then a failure', async () => {
    vi.useFakeTimers();
    try {
      const { http } = fakeHttp([status({ failed: true, update_required: true })]);
      const states = [
        { update_state: 'running' },
        new HubError('network', 'no answer'),
        { update_state: 'failed', update_error: '[-] No room' },
      ];
      const packages = http.get;
      http.get = vi.fn(async (path: string) => {
        if (path !== '/api/update-status') return packages(path);
        const next = states.shift();
        if (next instanceof Error) throw next;
        return next;
      }) as unknown as HubHttpClient['get'];
      render(KernelPackagesPanel, { names: ['usb-wifi'], http, pollMs: 50 });
      await settle();
      await fireEvent.click(screen.getByRole('button', { name: 'Update the Hub' }));
      await settle();
      for (let i = 0; i < 2; i++) {
        await vi.advanceTimersByTimeAsync(50);
        await settle();
        expect(screen.getByText(/Update started/)).toBeInTheDocument();
      }
      await vi.advanceTimersByTimeAsync(50);
      await settle();
      expect(screen.getByText(/No room/)).toBeInTheDocument();
      expect(screen.getByRole('button', { name: 'Update the Hub' })).toBeEnabled();
      expect(states).toEqual([]);
    } finally {
      vi.useRealTimers();
    }
  });

  it('an update that does not start says why', async () => {
    const { http } = fakeHttp([status({ failed: true, update_required: true })]);
    http.post = vi.fn(async () => {
      throw new HubError('http', 'A software update is already running', { status: 409 });
    }) as unknown as HubHttpClient['post'];
    render(KernelPackagesPanel, { names: ['usb-wifi'], http });
    await settle();
    await fireEvent.click(screen.getByRole('button', { name: 'Update the Hub' }));
    await settle();
    expect(screen.getByText(/already running/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Update the Hub' })).toBeEnabled();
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
    await fireEvent.click(screen.getByRole('button', { name: 'Remove' }));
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
    expect(screen.queryByRole('button', { name: 'Remove' })).toBeNull();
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
});
