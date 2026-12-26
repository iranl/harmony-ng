import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { HubConnectionState } from '../../lib/services/hub.svelte';
import AppShell from './AppShell.svelte';

// A screen that prints its props, fills the top bar and navigates through the router context.
vi.mock('../devices/DeviceScreen.svelte', () => import('../../test/harness/ParamsScreen.svelte'));

// The Remote screen's first load fails when a test asks for it, to reach the Retry state.
const remoteLoad = vi.hoisted(() => ({ failures: 0 }));
vi.mock('../../lib/router/routes', async (importOriginal) => {
  const original = await importOriginal<typeof import('../../lib/router/routes')>();
  return {
    ...original,
    routes: original.routes.map((route) =>
      route.name === 'remote'
        ? {
            ...route,
            load: () => {
              if (remoteLoad.failures > 0) {
                remoteLoad.failures -= 1;
                return Promise.reject(new Error('chunk failed'));
              }
              return route.load();
            },
          }
        : route,
    ),
  };
});

interface FakeViewport {
  setWidth(width: number): void;
}

class FakeMediaQuery {
  readonly listeners = new Set<() => void>();

  constructor(
    readonly query: string,
    public matches: boolean,
  ) {}

  addEventListener(_type: 'change', listener: () => void): void {
    this.listeners.add(listener);
  }

  removeEventListener(_type: 'change', listener: () => void): void {
    this.listeners.delete(listener);
  }

  update(matches: boolean): void {
    if (matches === this.matches) {
      return;
    }
    this.matches = matches;
    for (const listener of this.listeners) {
      listener();
    }
  }
}

function installMatchMedia(width: number): FakeViewport {
  const queries: FakeMediaQuery[] = [];
  let currentWidth = width;

  Object.defineProperty(window, 'matchMedia', {
    configurable: true,
    value: (query: string): FakeMediaQuery => {
      const media = new FakeMediaQuery(query, currentWidth >= minWidth(query));
      queries.push(media);
      return media;
    },
  });

  return {
    setWidth(next: number): void {
      currentWidth = next;
      for (const media of queries) {
        media.update(currentWidth >= minWidth(media.query));
      }
    },
  };
}

function minWidth(query: string): number {
  return Number(/\d+/.exec(query)?.[0] ?? 0);
}

function createHub(connection: HubConnectionState) {
  return {
    connection,
    configChanged: null,
    connectingVisible: false,
    resyncCount: 0,
    rfStatus: null,
    snapshot: null,
    activityState: null,
    activityProgress: null,
    sleepTimer: null,
    sleepTimerAt: 0,
    staleFiles: [],
    markFresh: vi.fn(),
    updateState: null,
    start: vi.fn(),
    dispose: vi.fn(),
    retry: vi.fn(),
    requireSignIn: vi.fn(),
  };
}

function renderShell(hub = createHub('connected')) {
  return render(AppShell, { hub });
}

function setHash(hash: string): void {
  window.history.replaceState(null, '', hash);
  window.dispatchEvent(new HashChangeEvent('hashchange'));
}

function setScroll(y: number): void {
  Object.defineProperty(window, 'scrollY', { configurable: true, value: y });
}

beforeEach(() => {
  window.history.replaceState(null, '', '#/');
  installMatchMedia(360);
  setScroll(0);
  vi.spyOn(window, 'scrollTo').mockImplementation(() => {});
});

afterEach(async () => {
  vi.restoreAllMocks();
  await setLocale('en');
});

describe('AppShell route parameters', () => {
  it('passes the route parameters to the screen and lets it navigate', async () => {
    setHash('#/devices/tv-1');
    renderShell();

    await waitFor(() =>
      expect(screen.getByTestId('params')).toHaveTextContent(JSON.stringify({ id: 'tv-1' })),
    );

    await userEvent.click(screen.getByRole('button', { name: 'Commands' }));

    await waitFor(() => expect(window.location.hash).toBe('#/devices/tv-1/commands'));
    expect(screen.getByTestId('params')).toHaveTextContent(JSON.stringify({ id: 'tv-1' }));
  });

  it('shows the title and actions the screen puts in the top bar while it is open', async () => {
    setHash('#/devices/tv-1');
    renderShell();

    expect(await screen.findByRole('heading', { name: 'Screen tv-1' })).toBeTruthy();
    expect(document.title).toBe('Screen tv-1 \u2013 Harmony-NG');
    await userEvent.click(screen.getByRole('button', { name: 'Refresh' }));
    expect(screen.getByTestId('refreshed')).toHaveTextContent('1');

    setHash('#/settings/users');

    expect(await screen.findByRole('heading', { name: 'Users and access' })).toBeTruthy();
    expect(screen.queryByRole('button', { name: 'Refresh' })).toBeNull();
    expect(document.title).toBe('Users and access \u2013 Harmony-NG');
  });

  it('keeps the screen, its focus and its scroll when it shows another tab of itself', async () => {
    setHash('#/devices/tv-1');
    renderShell();
    await userEvent.click(await screen.findByRole('button', { name: 'Refresh' }));
    vi.mocked(window.scrollTo).mockClear();

    const tab = screen.getByRole('button', { name: 'Commands tab' });
    await userEvent.click(tab);

    await waitFor(() => expect(window.location.hash).toBe('#/devices/tv-1/commands'));
    // The same screen: what it held is still there, and the tab keeps the focus.
    expect(screen.getByTestId('refreshed')).toHaveTextContent('1');
    expect(screen.getByRole('button', { name: 'Commands tab' })).toHaveFocus();
    expect(window.scrollTo).not.toHaveBeenCalled();
  });

  it('moves the focus to the heading and the scroll to the top once Retry loads the first route', async () => {
    remoteLoad.failures = 1;
    setScroll(300);
    renderShell();

    await userEvent.click(await screen.findByRole('button', { name: 'Retry' }));

    const heading = await screen.findByRole('heading', { name: 'Remote' });
    await waitFor(() => expect(document.activeElement).toBe(heading));
    expect(window.scrollTo).toHaveBeenLastCalledWith(0, 0);
  });
});
