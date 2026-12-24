import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { appSnackbar } from '../../lib/components/snackbar.svelte.js';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { ActivityControl } from '../../lib/services/activity-control.svelte';
import { HubError } from '../../lib/services/http';
import type { HubConnectionState, HubStore } from '../../lib/services/hub.svelte';
import type { HubsStore } from '../../lib/services/hubs.svelte';
import { SessionStore, type SessionHttp } from '../../lib/services/session.svelte';
import { LocalStorageStore } from '../../lib/services/storage';
import { hubSettingsFixture } from '../../test/fixtures/settings';
import { rfStatusFixture } from '../../test/fixtures/rfStatus';
import { snapshotFixture } from '../../test/fixtures/snapshot';
import { homeLayout } from '../../lib/design/home-layout.svelte';
import {
  activityHarness,
  activityState,
  completedFrame,
  stepFrame,
} from '../../test/harness/activity-hub.svelte';
import AppShell from './AppShell.svelte';
import { DryRunState, type DryRunHttp } from './dry-run.svelte';

interface FakeViewport {
  setWidth(width: number): void;
}

class FakeMediaQuery {
  readonly listeners = new Set<(event: Event) => void>();

  constructor(
    readonly query: string,
    public matches: boolean,
  ) {}

  addEventListener(_type: 'change', listener: (event: Event) => void): void {
    this.listeners.add(listener);
  }

  removeEventListener(_type: 'change', listener: (event: Event) => void): void {
    this.listeners.delete(listener);
  }

  update(matches: boolean): void {
    if (matches === this.matches) {
      return;
    }
    this.matches = matches;
    // Svelte's own media queries read the event.
    for (const listener of this.listeners) {
      listener(new Event('change'));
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

function createHub(
  connection: HubConnectionState,
  snapshot: HubStore['snapshot'] = null,
  connectingVisible = false,
) {
  return {
    connection,
    configChanged: null,
    connectingVisible,
    resyncCount: 0,
    rfStatus: null,
    snapshot,
    activityState: null,
    activityProgress: null,
    sleepTimer: null,
    staleFiles: [],
    markFresh: vi.fn(),
    updateState: null,
    start: vi.fn(),
    dispose: vi.fn(),
    retry: vi.fn(),
    requireSignIn: vi.fn(),
  };
}

type ShellHubs = Pick<HubsStore, 'active' | 'activeId' | 'hubs'>;

/** The Hubs this app knows, the first one active; none for null. */
function savedHubs(...names: [null] | string[]): ShellHubs {
  const hubs = names
    .filter((name) => name !== null)
    .map((name) => ({ id: `hub-${name}`, name, url: `http://${name.toLowerCase()}.local:8089` }));
  return { hubs, active: hubs[0] ?? null, activeId: hubs[0]?.id ?? null };
}

function renderShell(
  hub = createHub('connected'),
  session: Pick<SessionStore, 'status' | 'role' | 'signIn' | 'refresh'> = {
    status: 'open',
    role: 'admin',
    signIn: vi.fn(),
    refresh: vi.fn(),
  },
  settingsHttp = fakeSettingsHttp(false),
  hubs: {
    wrapped: boolean;
    canChoose?: boolean;
    hubs: ShellHubs;
    selectHub?: (id: string | null) => Promise<boolean>;
  } = {
    wrapped: false,
    hubs: savedHubs(null),
  },
) {
  return render(AppShell, {
    hub,
    session,
    dryRun: new DryRunState(settingsHttp as unknown as DryRunHttp),
    ...hubs,
  });
}

function renderWithActivities(activities: ActivityControl) {
  return render(AppShell, {
    hub: createHub('connected'),
    session: { status: 'open', role: 'admin', signIn: vi.fn(), refresh: vi.fn() },
    dryRun: new DryRunState(fakeSettingsHttp(false) as unknown as DryRunHttp),
    activities,
  });
}

function fakeSettingsHttp(dryRun: boolean) {
  return {
    get: vi.fn(async () => ({ ...hubSettingsFixture, dry_run: dryRun })),
    post: vi.fn(async (_path: string, body: { dry_run: boolean }) => ({
      ...hubSettingsFixture,
      dry_run: body.dry_run,
    })),
  };
}

function setWidth(width: number): void {
  viewport.setWidth(width);
}

function setHash(hash: string): void {
  window.history.replaceState(null, '', hash);
  window.dispatchEvent(new HashChangeEvent('hashchange'));
}

function setScroll(y: number): void {
  Object.defineProperty(window, 'scrollY', { configurable: true, value: y });
}

/** jsdom lays nothing out: gives the elements of these classes a size. */
function stubLayout(sizes: Record<string, [width: number, height: number]>): void {
  for (const [property, axis] of [
    ['offsetWidth', 0],
    ['offsetHeight', 1],
  ] as const) {
    vi.spyOn(HTMLElement.prototype, property, 'get').mockImplementation(function (
      this: HTMLElement,
    ) {
      return sizes[this.classList[0] ?? '']?.[axis] ?? 0;
    });
  }
}

let viewport: FakeViewport;

beforeEach(() => {
  window.history.replaceState(null, '', '#/');
  viewport = installMatchMedia(360);
  setScroll(0);
  vi.spyOn(window, 'scrollTo').mockImplementation(() => {});
});

afterEach(async () => {
  appSnackbar().clear();
  vi.restoreAllMocks();
  await setLocale('en');
});

describe('AppShell', () => {
  it('shows the four tabs and opens Remote on compact screens', async () => {
    const { container } = renderShell();

    // The first test to load the Remote screen, a lazy chunk: on a busy CI runner its import alone
    // can take most of a second.
    expect(await screen.findByRole('heading', { name: 'Remote' }, { timeout: 5000 })).toBeTruthy();
    const nav = screen.getByRole('navigation', { name: 'Primary' });
    expect(nav).toBeTruthy();
    expect(within(nav).getAllByRole('link')).toHaveLength(4);
    // Under the title, the Hub and its connection, a link to the Hubs page (UI_DESIGN 6.2).
    expect(screen.getByRole('link', { name: 'Hub · connected' })).toHaveAttribute(
      'href',
      '#/settings/hubs',
    );
    expect(container.querySelector('.bottom-bar')).not.toBeNull();
    expect(container.querySelector('.nav-rail')).toBeNull();
    expect(screen.getByRole('link', { name: 'Remote' })).toHaveAttribute('aria-current', 'page');
    expect(document.title).toBe('Remote \u2013 Harmony-NG');
  });

  it('uses the navigation rail on expanded screens', async () => {
    setWidth(1024);
    const { container } = renderShell();

    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();
    expect(container.querySelector('.nav-rail')).not.toBeNull();
    expect(container.querySelector('.bottom-bar')).toBeNull();
  });

  it('has no activity bar on a phone, whose header does its work', async () => {
    setWidth(700);
    const { control, stop } = activityHarness({ state: activityState('1001', 2) });
    try {
      renderWithActivities(control);
      expect(await screen.findByRole('region', { name: 'Activities' })).toBeVisible();

      setWidth(599);
      await waitFor(() => expect(screen.queryByRole('region', { name: 'Activities' })).toBeNull());
    } finally {
      stop();
    }
  });

  describe.each([600, 1024])('the activity bar at %i px', (width) => {
    const bar = () => screen.queryByRole('region', { name: 'Activities' });
    let harness: ReturnType<typeof activityHarness>;

    async function open(hash: string, state = activityState('1001', 2)) {
      setWidth(width);
      setHash(hash);
      harness = activityHarness({ state });
      renderWithActivities(harness.control);
      await waitFor(() => expect(harness.control.activities).not.toBeNull());
    }

    afterEach(() => harness.stop());

    it('shows on the Remote tab', async () => {
      await open('#/remote');
      expect(await screen.findByRole('region', { name: 'Activities' })).toBeVisible();
    });

    it.each([
      '#/activities',
      '#/activities/new',
      '#/activities/1001/edit',
      '#/devices',
      '#/devices/2001',
      '#/devices/2001/settings',
      '#/settings',
      '#/settings/app',
    ])('is left out of %s, where a tap would change what runs', async (hash) => {
      await open(hash);
      expect(bar()).toBeNull();
    });

    it('comes back with the Remote tab', async () => {
      await open('#/devices');
      await userEvent.click(screen.getByRole('link', { name: 'Remote' }));
      await waitFor(() => expect(bar()).toBeVisible());
    });

    it('still shows a start and the step it could not send on Devices', async () => {
      await open('#/devices', activityState('-1', 0));
      harness.push({ activityState: activityState('-1', 1) });
      harness.push({ activityProgress: stepFrame('1001', 1, 1, 'Amp InputHdmi1', -6) });
      expect(screen.getByText('Starting Watch TV…', { selector: '.title' })).toBeVisible();
      expect(screen.getByRole('button', { name: 'Cancel' })).toBeVisible();
      expect(screen.queryByRole('button', { name: 'Power Off' })).toBeNull();

      harness.push({ activityState: activityState('1001', 2), activityProgress: null });
      harness.push({ activityProgress: completedFrame('1001', 1) });
      expect(screen.getByRole('alert')).toHaveTextContent('1 step of Watch TV was not sent.');
      expect(screen.getByRole('link', { name: 'Fix' })).toBeVisible();
    });

    it('still reports a refused request on Devices', async () => {
      await open('#/devices', activityState('-1', 0));
      harness.http.post.mockRejectedValueOnce(new HubError('network', 'Cannot reach the Hub'));
      await harness.control.startActivity('1001');
      expect(
        await screen.findByText('Could not start Watch TV: Cannot reach the Hub'),
      ).toBeVisible();
    });
  });

  it('keeps the bottom bar on medium screens', async () => {
    setWidth(700);
    const { container } = renderShell();

    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();
    expect(container.querySelector('.bottom-bar')).not.toBeNull();
    expect(container.querySelector('.nav-rail')).toBeNull();
  });

  it('switches layout when the window crosses the expanded breakpoint', async () => {
    const { container } = renderShell();
    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();
    expect(container.querySelector('.bottom-bar')).not.toBeNull();

    setWidth(1024);

    await waitFor(() => expect(container.querySelector('.nav-rail')).not.toBeNull());
    expect(container.querySelector('.bottom-bar')).toBeNull();
  });

  it('switches tabs from the navigation', async () => {
    renderShell();
    await screen.findByRole('heading', { name: 'Remote' });

    await userEvent.click(screen.getByRole('link', { name: 'Activities' }));

    const heading = await screen.findByRole('heading', { name: 'Activities' });
    expect(heading).toHaveFocus();
    expect(document.title).toBe('Activities \u2013 Harmony-NG');
    expect(screen.getByRole('link', { name: 'Activities' })).toHaveAttribute(
      'aria-current',
      'page',
    );
  });

  it('shows the top bar and hides the bottom bar on a compact sub-page', async () => {
    setHash('#/settings/users');
    const { container } = renderShell();

    expect(await screen.findByRole('heading', { name: 'Users and access' })).toBeTruthy();
    expect(document.title).toBe('Users and access \u2013 Harmony-NG');
    expect(screen.getByRole('button', { name: 'Back' })).toBeTruthy();
    expect(container.querySelector('.bottom-bar')).toBeNull();
  });

  it('keeps the bottom bar on a medium sub-page', async () => {
    setWidth(700);
    setHash('#/devices/tv-1');
    const { container } = renderShell();

    expect(await screen.findByRole('heading', { name: 'Device' })).toBeTruthy();
    expect(container.querySelector('.bottom-bar')).not.toBeNull();
  });

  it('goes back to the parent of a deep link with no history', async () => {
    setHash('#/devices/tv-1');
    renderShell();
    await screen.findByRole('heading', { name: 'Device' });

    await userEvent.click(screen.getByRole('button', { name: 'Back' }));

    expect(await screen.findByRole('heading', { name: 'Devices' })).toBeTruthy();
  });

  it('starts a new screen at the top of the page', async () => {
    renderShell();
    await screen.findByRole('heading', { name: 'Remote' });
    setScroll(240);
    vi.mocked(window.scrollTo).mockClear();

    await userEvent.click(screen.getByRole('link', { name: 'Devices' }));
    await screen.findByRole('heading', { name: 'Devices' });

    expect(window.scrollTo).toHaveBeenCalledWith(0, 0);
  });

  it('restores the previous scroll position on browser back', async () => {
    renderShell();
    await screen.findByRole('heading', { name: 'Remote' });
    setScroll(240);

    await userEvent.click(screen.getByRole('link', { name: 'Activities' }));
    await screen.findByRole('heading', { name: 'Activities' });
    vi.mocked(window.scrollTo).mockClear();

    window.history.replaceState({ harmonyRouterIndex: 0 }, '', '#/remote');
    window.dispatchEvent(new PopStateEvent('popstate'));

    const heading = await screen.findByRole('heading', { name: 'Remote' });
    await waitFor(() => expect(window.scrollTo).toHaveBeenCalledWith(0, 240));
    expect(heading).toHaveFocus();
  });

  it('shows the not-found screen for an unknown address', async () => {
    setHash('#/does-not-exist');
    renderShell();

    expect(await screen.findByRole('heading', { name: 'Page not found' })).toBeTruthy();
    expect(screen.getByRole('link', { name: 'Open Remote' })).toHaveAttribute('href', '#/remote');
  });

  it('renders in the selected language', async () => {
    await setLocale('de');
    renderShell();

    expect(await screen.findByRole('heading', { name: 'Fernbedienung' })).toBeTruthy();
    expect(screen.getByRole('navigation', { name: 'Hauptnavigation' })).toBeTruthy();
    expect(document.title).toBe('Fernbedienung \u2013 Harmony-NG');
  });

  it('shows the unreachable banner and retries the connection', async () => {
    const hub = createHub('unreachable');
    renderShell(hub);

    expect(await screen.findByText('Hub unreachable')).toBeTruthy();
    await userEvent.click(screen.getByRole('button', { name: 'Retry' }));

    expect(hub.retry).toHaveBeenCalledOnce();
  });

  it('opens a wrapped app with no Hub chosen on the connect screen alone', async () => {
    vi.stubGlobal(
      'fetch',
      vi.fn(() => new Promise(() => {})),
    );
    renderShell(createHub('unreachable'), undefined, undefined, {
      wrapped: true,
      hubs: savedHubs(null),
    });

    expect(await screen.findByRole('heading', { name: 'Connect to your Hub' })).toBeTruthy();
    expect(screen.queryByText('Hub unreachable')).toBeNull();
    expect(screen.queryByRole('navigation')).toBeNull();
    expect(screen.queryByRole('heading', { name: 'Remote' })).toBeNull();
    vi.unstubAllGlobals();
  });

  it('shows the screens of a wrapped app once a Hub is chosen', async () => {
    renderShell(createHub('connected'), undefined, undefined, {
      wrapped: true,
      hubs: savedHubs('A'),
    });

    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();
    expect(screen.queryByRole('heading', { name: 'Connect to your Hub' })).toBeNull();
  });

  it('names the Hub from its snapshot, else the saved Hub, else "Hub"', async () => {
    const wrappedHub = (hub = createHub('connected')) =>
      renderShell(hub, undefined, undefined, {
        wrapped: true,
        hubs: savedHubs('Den'),
      });

    const first = wrappedHub(createHub('connected', snapshotFixture));
    expect(await screen.findByRole('link', { name: 'Test Hub · connected' })).toBeTruthy();
    first.unmount();

    const second = wrappedHub();
    expect(await screen.findByRole('link', { name: 'Den · connected' })).toBeTruthy();
    second.unmount();

    renderShell();
    expect(await screen.findByRole('link', { name: 'Hub · connected' })).toBeTruthy();
  });

  it('checks the app version against the Hub in a wrapped app, not in the page it serves', async () => {
    const fetch = vi.fn(async () =>
      Response.json({ status: 'ok', service: 'hub_daemon', min_app_version: '1.3.0' }),
    );
    vi.stubGlobal('fetch', fetch);
    const healthReads = () =>
      fetch.mock.calls.filter(([url]: unknown[]) => String(url).endsWith('/health')).length;

    const served = renderShell();
    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();
    await tick();
    expect(healthReads()).toBe(0);
    served.unmount();

    renderShell(createHub('connected'), undefined, undefined, {
      wrapped: true,
      hubs: savedHubs('A'),
    });
    await waitFor(() => expect(healthReads()).toBe(1));
    vi.unstubAllGlobals();
  });

  it('shows no connection banner nor word while the Hub is connecting, in the grace period', async () => {
    renderShell(createHub('connecting'));

    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();
    expect(screen.queryByRole('alert')).toBeNull();
    expect(screen.getByRole('link', { name: 'Hub' })).toHaveAttribute('href', '#/settings/hubs');
  });

  it('says connecting under the title once the grace period is over', async () => {
    renderShell(createHub('connecting', null, true));

    expect(await screen.findByRole('link', { name: 'Hub · connecting…' })).toBeTruthy();
  });

  it('shows the sign-in card instead of the screen when the Hub refuses the socket', async () => {
    const { container } = renderShell(createHub('unauthorized'));

    expect(await screen.findByRole('heading', { name: 'Sign in' })).toBeTruthy();
    expect(container.querySelectorAll('.banner')).toHaveLength(0);
    expect(screen.getByText('Sign-in required on this Hub')).toBeTruthy();
    expect(screen.queryByRole('heading', { name: 'Remote' })).toBeNull();
  });

  it('leaves the Hubs page open without a sign-in, to choose another Hub', async () => {
    renderShell(createHub('unauthorized'));

    await userEvent.click(await screen.findByRole('link', { name: 'Hubs' }));

    expect(await screen.findByRole('list', { name: 'Hubs' })).toBeVisible();
    expect(screen.queryByRole('heading', { name: 'Sign in' })).toBeNull();

    setHash('#/settings');
    expect(await screen.findByRole('heading', { name: 'Sign in' })).toBeVisible();
  });

  describe('with several Hubs', () => {
    const den = () => ({
      wrapped: true,
      hubs: savedHubs('Den', 'Study'),
      selectHub: vi.fn(async () => true),
    });
    const openMenu = async (name: RegExp) =>
      userEvent.click(await screen.findByRole('button', { name }));

    it('switches Hubs from the rail, with the active one checked', async () => {
      setWidth(1200);
      const hubs = den();
      renderShell(createHub('connected'), undefined, undefined, hubs);

      const rail = screen.getByRole('navigation');
      await userEvent.click(within(rail).getByRole('button', { name: 'Den' }));
      expect(screen.getByRole('menuitemradio', { name: 'Den' })).toBeChecked();
      expect(screen.getByRole('menuitemradio', { name: 'Study' })).not.toBeChecked();

      await userEvent.click(screen.getByRole('menuitemradio', { name: 'Study' }));
      expect(hubs.selectHub).toHaveBeenCalledWith('hub-Study');
      await waitFor(() => expect(appSnackbar().current?.message).toBe('Now using Study'));
    });

    it('switches Hubs from the line under the title on a phone, or opens the Hubs page', async () => {
      setWidth(400);
      setHash('#/devices');
      const hubs = den();
      renderShell(createHub('connected'), undefined, undefined, hubs);

      await openMenu(/^Den · connected/);
      await userEvent.click(screen.getByRole('menuitemradio', { name: 'Den' }));
      expect(hubs.selectHub).not.toHaveBeenCalled();

      await openMenu(/^Den · connected/);
      await userEvent.click(screen.getByRole('menuitem', { name: 'Manage Hubs' }));
      expect(window.location.hash).toBe('#/settings/hubs');
    });

    it("leaves a sub-page, which is about the other Hub, for its tab's first page", async () => {
      setWidth(1200);
      setHash('#/settings/app');
      const hubs = den();
      renderShell(createHub('connected'), undefined, undefined, hubs);

      await openMenu(/^Den$/);
      await userEvent.click(screen.getByRole('menuitemradio', { name: 'Study' }));
      // The tab's page loads first.
      await waitFor(() => expect(hubs.selectHub).toHaveBeenCalledWith('hub-Study'), {
        timeout: 4000,
      });
      expect(window.location.hash).toBe('#/settings');
    });

    it('has no menu for a single Hub, nor in a page that has only its own', async () => {
      setWidth(1200);
      const { unmount } = renderShell(undefined, undefined, undefined, {
        wrapped: true,
        hubs: savedHubs('Den'),
      });
      expect(await screen.findByRole('heading', { level: 1 })).toBeVisible();
      expect(screen.queryByRole('button', { name: 'Den' })).toBeNull();
      unmount();

      renderShell(undefined, undefined, undefined, { ...den(), wrapped: false, canChoose: false });
      expect(await screen.findByRole('heading', { level: 1 })).toBeVisible();
      expect(screen.queryByRole('button', { name: 'Den' })).toBeNull();
    });
  });

  it('asks for the sign-in on the Hubs page too when the app has only this Hub', async () => {
    setHash('#/settings/hubs');
    renderShell(createHub('unauthorized'), undefined, undefined, {
      wrapped: false,
      canChoose: false,
      hubs: savedHubs(null),
    });

    expect(await screen.findByRole('heading', { name: 'Sign in' })).toBeVisible();
    expect(screen.queryByRole('link', { name: 'Hubs' })).toBeNull();
  });

  it.each([
    ['signed-out', 1],
    ['open', 0],
    ['unknown', 0],
  ] as const)('tells the Hub store a %s account needs a sign-in', async (status, calls) => {
    const hub = createHub('connecting');
    renderShell(hub, { status, role: null, signIn: vi.fn(), refresh: vi.fn() });
    await tick();

    expect(hub.requireSignIn).toHaveBeenCalledTimes(calls);
  });

  it('brings back the same screen once signed in', async () => {
    const http = {
      token: null as string | null,
      setToken: vi.fn((token: string | null) => void (http.token = token)),
      setOnUnauthorized: vi.fn(),
      get: vi.fn(async () => ({ ok: true, auth_enabled: true, authenticated: false })),
      post: vi.fn(async () => ({ ok: true, access_token: 'hht_x', username: 'a', role: 'admin' })),
    };
    const session = new SessionStore(http as unknown as SessionHttp, new LocalStorageStore(null));
    await session.start();
    setHash('#/devices');
    renderShell(createHub('connected'), session);

    expect(await screen.findByRole('heading', { name: 'Sign in' })).toBeTruthy();
    await userEvent.type(screen.getByLabelText('User name'), 'a');
    await userEvent.type(screen.getByLabelText('Password'), 'b');
    await userEvent.click(screen.getByRole('button', { name: 'Sign in' }));

    expect(await screen.findByRole('heading', { name: 'Devices' })).toBeTruthy();
    expect(screen.queryByRole('heading', { name: 'Sign in' })).toBeNull();
  });

  it.each<[HubConnectionState, number]>([
    ['connected', 1],
    ['connecting', 0],
    ['unreachable', 0],
  ])('asks for the account again when it is unknown and the Hub is %s', async (state, calls) => {
    const session = { status: 'unknown' as const, role: null, signIn: vi.fn(), refresh: vi.fn() };
    renderShell(createHub(state), session);

    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();
    expect(session.refresh).toHaveBeenCalledTimes(calls);
  });

  it('shows the account once the Hub is back after a start out of reach', async () => {
    const account = {
      ok: true,
      auth_enabled: true,
      authenticated: true,
      username: 'alice',
      role: 'admin',
    };
    const http = {
      token: 'Bearer hht_kept' as string | null,
      setToken: vi.fn(),
      setOnUnauthorized: vi.fn(),
      get: vi
        .fn()
        .mockRejectedValueOnce(new TypeError('Failed to fetch'))
        .mockResolvedValue(account),
      post: vi.fn(),
    };
    const session = new SessionStore(http as unknown as SessionHttp, new LocalStorageStore(null));
    await session.start();
    expect(session.status).toBe('unknown');
    renderShell(createHub('connected'), session);

    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();
    await waitFor(() => expect(session.status).toBe('signed-in'));
    expect(session.username).toBe('alice');
    expect(http.get).toHaveBeenCalledTimes(2);
  });

  it('moves the focus to the sign-in card, then back to the screen once signed in', async () => {
    const http = {
      token: 'Bearer hht_kept' as string | null,
      setToken: vi.fn((token: string | null) => void (http.token = token)),
      setOnUnauthorized: vi.fn(),
      get: vi.fn(async () => ({
        ok: true,
        auth_enabled: true,
        authenticated: true,
        username: 'a',
        role: 'admin',
      })),
      post: vi.fn(async () => ({ ok: true, access_token: 'hht_x', username: 'a', role: 'admin' })),
    };
    const session = new SessionStore(http as unknown as SessionHttp, new LocalStorageStore(null));
    await session.start();
    setHash('#/devices');
    renderShell(createHub('connected'), session);
    expect(await screen.findByRole('heading', { name: 'Devices' })).toBeTruthy();

    await session.signOut();
    const card = await screen.findByRole('heading', { name: 'Sign in' });
    await waitFor(() => expect(document.activeElement).toBe(card));

    await userEvent.type(screen.getByLabelText('User name'), 'a');
    await userEvent.type(screen.getByLabelText('Password'), 'b');
    await userEvent.click(screen.getByRole('button', { name: 'Sign in' }));
    const heading = await screen.findByRole('heading', { name: 'Devices' });
    await waitFor(() => expect(document.activeElement).toBe(heading));
  });

  const adminOnlyText =
    'This page is for administrators: sign in with an administrator account to open it.';

  it('shows "Admin only" to the user role instead of an admin page opened by its address', async () => {
    setHash('#/settings/later');
    renderShell(createHub('connected'), {
      status: 'signed-in',
      role: 'user',
      signIn: vi.fn(),
      refresh: vi.fn(),
    });

    const note = (await screen.findByText(adminOnlyText)).closest('.empty-state') as HTMLElement;
    expect(screen.getByRole('heading', { name: 'Settings' })).toBeTruthy();
    expect(screen.queryByText('This screen is not available yet.')).toBeNull();

    expect(within(note).queryByRole('button')).toBeNull();
    await userEvent.click(screen.getByRole('button', { name: 'Back' }));

    expect(await screen.findByRole('list', { name: 'Settings' })).toBeTruthy();
  });

  it('waits for the role before it opens an admin page', async () => {
    let answer: (me: unknown) => void = () => {};
    const http = {
      token: 'Bearer hht_kept' as string | null,
      setToken: vi.fn(),
      setOnUnauthorized: vi.fn(),
      get: vi.fn(() => new Promise((resolve) => (answer = resolve))),
      post: vi.fn(),
    };
    const session = new SessionStore(http as unknown as SessionHttp, new LocalStorageStore(null));
    const started = session.start();
    setHash('#/settings/later');
    renderShell(createHub('connected'), session);
    // The page's screen is loaded, so only the unknown role keeps it from mounting.
    await import('../settings/SettingsSectionScreen.svelte');
    await tick();

    expect(screen.getByText('Loading…')).toBeTruthy();
    expect(screen.queryByText('This screen is not available yet.')).toBeNull();

    answer({ ok: true, auth_enabled: true, authenticated: true, username: 'bob', role: 'user' });
    await started;

    expect(await screen.findByText(adminOnlyText)).toBeTruthy();
    expect(screen.queryByText('This screen is not available yet.')).toBeNull();
    expect(http.get).toHaveBeenCalledTimes(1);
  });

  it('opens an admin page for an admin', async () => {
    setHash('#/settings/later');
    renderShell(createHub('connected'), {
      status: 'signed-in',
      role: 'admin',
      signIn: vi.fn(),
      refresh: vi.fn(),
    });

    expect(await screen.findByText('This screen is not available yet.')).toBeTruthy();
    expect(screen.queryByText(adminOnlyText)).toBeNull();
  });

  it('opens the pages of every role for the user role', async () => {
    setHash('#/settings/app');
    renderShell(createHub('connected'), {
      status: 'signed-in',
      role: 'user',
      signIn: vi.fn(),
      refresh: vi.fn(),
    });

    expect(await screen.findByRole('combobox', { name: 'Control layout' })).toBeTruthy();
    expect(await screen.findByRole('combobox', { name: 'Language' })).toBeTruthy();
    expect(screen.queryByText(adminOnlyText)).toBeNull();
  });

  it.each<[HubConnectionState, string | null, boolean]>([
    ['connecting', null, false],
    ['connected', null, false],
    ['unreachable', 'Hub unreachable', true],
  ])('shows the banner of the %s state', async (state, message, retry) => {
    const { container } = renderShell(createHub(state));
    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();

    const banners = container.querySelectorAll('.banner');
    if (message === null) {
      expect(banners).toHaveLength(0);
      return;
    }
    expect(banners).toHaveLength(1);
    await waitFor(() => expect(banners[0]).toHaveTextContent(message));
    expect(screen.queryByRole('button', { name: 'Retry' }) !== null).toBe(retry);
  });

  const dryRunText = 'Dry run on: nothing goes out over infrared, Bluetooth or MQTT.';

  it('warns of a dry run and turns it off for an admin, then the focus goes to the heading', async () => {
    const http = fakeSettingsHttp(true);
    renderShell(createHub('connected'), undefined, http);

    await userEvent.click(await screen.findByRole('button', { name: 'Turn off' }));

    await waitFor(() => expect(screen.queryByText(dryRunText)).toBeNull());
    expect(http.post).toHaveBeenCalledExactlyOnceWith('/api/settings', { dry_run: false });
    expect(document.activeElement).toBe(screen.getByRole('heading', { name: 'Remote' }));
  });

  it('warns the user role of a dry run without Turn off', async () => {
    const session = {
      status: 'signed-in' as const,
      role: 'user' as const,
      signIn: vi.fn(),
      refresh: vi.fn(),
    };
    renderShell(createHub('connected'), session, fakeSettingsHttp(true));

    expect(await screen.findByText(dryRunText)).toBeTruthy();
    expect(screen.queryByRole('button', { name: 'Turn off' })).toBeNull();
  });

  it('starts the Hub on mount and disposes it on teardown', async () => {
    const hub = createHub('connected');
    const { unmount } = renderShell(hub);

    await waitFor(() => expect(hub.start).toHaveBeenCalledOnce());
    unmount();
    expect(hub.dispose).toHaveBeenCalledOnce();
  });

  it('mounts the development gallery on its own route', async () => {
    setHash('#/dev/gallery');
    renderShell();

    expect(await screen.findByRole('heading', { name: 'Component gallery' })).toBeTruthy();
  });

  it('shows the app snackbars in a polite live region until they are dismissed', async () => {
    renderShell();
    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();

    appSnackbar().show('Saved.');

    const message = await screen.findByText('Saved.');
    expect(message).toHaveAttribute('aria-live', 'polite');
    await userEvent.click(screen.getByRole('button', { name: 'Close' }));
    expect(screen.queryByText('Saved.')).toBeNull();
  });

  it.each<[string, number, [number, number], string, string]>([
    ['bottom bar', 360, [360, 720], '0px', '80px'],
    ['rail', 1024, [936, 800], '88px', '0px'],
  ])('keeps the snackbar off the %s', async (_bar, width, main, left, bottom) => {
    setWidth(width);
    stubLayout({ shell: [width, 800], shell__main: main });
    const { container } = renderShell();
    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();

    const host = container.querySelector<HTMLElement>('.snackbar')?.parentElement;
    expect(host?.style.getPropertyValue('--snackbar-inset-left')).toBe(left);
    expect(host?.style.getPropertyValue('--snackbar-inset-bottom')).toBe(bottom);
  });
});

describe('Classic phone home', () => {
  beforeEach(() => homeLayout.select('classic'));
  afterEach(() => homeLayout.select('standard'));

  function runningHome() {
    const harness = activityHarness({ state: activityState('1001', 2) });
    harness.stop();
    renderWithActivities(harness.control);
    return harness;
  }

  it('starts at Activities and reopens the running remote without sending a command', async () => {
    const { http } = runningHome();
    const row = await screen.findByRole('button', { name: /^Watch TV/ });
    expect(window.location.hash).toBe('#/activities');
    expect(screen.getAllByText('Watch TV')).toHaveLength(1);
    expect(screen.getByRole('link', { name: 'Devices' })).toHaveAttribute('href', '#/devices');
    await userEvent.click(row);
    expect(window.location.hash).toBe('#/remote');
    expect(http.post).not.toHaveBeenCalled();
  });

  it('only powers off from the separate power button', async () => {
    const { http } = runningHome();
    await userEvent.click(await screen.findByRole('button', { name: 'Turn off Watch TV' }));
    expect(http.post).toHaveBeenCalledExactlyOnceWith('/api/activity-stop', {});
    expect(window.location.hash).toBe('#/activities');
  });

  it('starts another activity once and opens its remote', async () => {
    const { http } = runningHome();
    await userEvent.click(await screen.findByRole('button', { name: 'Listen to Music' }));
    expect(http.post).toHaveBeenCalledExactlyOnceWith('/api/activity-start', { activity: '1002' });
    expect(window.location.hash).toBe('#/remote');
  });

  it('resolves home using the current layout and window size without a reload', async () => {
    homeLayout.select('standard');
    setHash('#/settings/app');
    renderShell();
    const picker = await screen.findByRole(
      'combobox',
      { name: 'Phone home screen' },
      { timeout: 5000 },
    );
    await userEvent.selectOptions(picker, 'classic');
    setHash('#/');
    await waitFor(() => expect(window.location.hash).toBe('#/activities'));

    setWidth(900);
    setHash('#/');
    await waitFor(() => expect(window.location.hash).toBe('#/remote'));
    setWidth(360);
    setHash('#/');
    await waitFor(() => expect(window.location.hash).toBe('#/activities'));

    setHash('#/settings/app');
    await userEvent.selectOptions(
      await screen.findByRole('combobox', { name: 'Phone home screen' }),
      'standard',
    );
    setHash('#/');
    await waitFor(() => expect(window.location.hash).toBe('#/remote'));
  });

  it('flags pending sync on the menu button and clears it after a push', async () => {
    const hub = createHub('connected');
    const { rerender } = render(AppShell, {
      hub: { ...hub, rfStatus: { ...rfStatusFixture, sync_pending: true } },
      session: { status: 'open', role: 'admin', signIn: vi.fn(), refresh: vi.fn() },
      dryRun: new DryRunState(fakeSettingsHttp(false) as unknown as DryRunHttp),
    });
    const button = await screen.findByRole('button', { name: /Menu.*Pending changes/ });
    expect(button.querySelector('.sync-dot')).toBeVisible();
    await rerender({ hub: { ...hub, rfStatus: rfStatusFixture } });
    expect(button).toHaveAccessibleName('Menu');
    expect(button.querySelector('.sync-dot')).toBeNull();
  });

  it('keeps explicit routes and larger windows on their usual screens', async () => {
    setWidth(900);
    renderShell();
    await waitFor(() => expect(window.location.hash).toBe('#/remote'));
    setWidth(360);
    setHash('#/settings/app');
    const picker = await screen.findByRole(
      'combobox',
      { name: 'Phone home screen' },
      { timeout: 5000 },
    );
    expect(picker).toHaveValue('classic');
    await userEvent.selectOptions(picker, 'standard');
    expect(localStorage.getItem('harmony-ng.home-layout')).toBe('standard');
  });
});
