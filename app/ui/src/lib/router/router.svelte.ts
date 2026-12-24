import { getContext, setContext, untrack, type Component } from 'svelte';
import { ROUTER_CONTEXT } from './context';
import { normalizePath, type RouteParams } from './match';
import {
  notFoundRoute,
  redirects,
  resolvePath,
  routes,
  type AppRoute,
  type Redirect,
  type RouteLoader,
  type ScreenProps,
} from './routes';

export type RouterStatus = 'idle' | 'loading' | 'ready' | 'not-found' | 'error';

export type { ScreenProps } from './routes';

export type RouteComponent = Component<ScreenProps>;

/** Why the router is showing a screen; the shell uses it to manage focus and scroll. */
export type NavigationKind = 'initial' | 'push' | 'replace' | 'pop';

export interface NavigationEvent {
  readonly id: number;
  readonly kind: NavigationKind;
  /** Window scroll to restore; `null` means leave the scroll position alone (first load). */
  readonly scroll: number | null;
  /** The screen stays as it is (a tab of it was picked): no focus move, no scroll. */
  readonly keepFocus?: boolean;
}

export interface RouterOptions {
  readonly routes?: readonly AppRoute[];
  readonly redirects?: readonly Redirect[];
  readonly notFound?: AppRoute;
}

interface HarmonyHistoryState {
  harmonyRouterIndex?: number;
}

function readHistoryIndex(): number {
  const state: unknown = window.history.state;
  if (typeof state === 'object' && state !== null && 'harmonyRouterIndex' in state) {
    const value = (state as HarmonyHistoryState).harmonyRouterIndex;
    if (typeof value === 'number' && Number.isInteger(value) && value >= 0) {
      return value;
    }
  }
  return -1;
}

function historyStateBase(): Record<string, unknown> {
  const state: unknown = window.history.state;
  return typeof state === 'object' && state !== null
    ? { ...(state as Record<string, unknown>) }
    : {};
}

export interface LeaveGuardOptions {
  /** The screen's changes go to the remotes: the RF banner holds Push back while they are unsaved. */
  readonly holdsPush?: boolean;
  /**
   * The changes are on their way to the Hub. Leaving then waits for its answer without asking:
   * it goes on once they are stored, and asks as usual if they are still unsaved (the save
   * failed, or the form changed meanwhile). Until then the screen stays, Push held back.
   */
  readonly saving?: () => boolean;
}

interface LeaveGuard {
  readonly dirty: () => boolean;
  readonly holdsPush: boolean;
  readonly saving: () => boolean;
}

const notSaving = () => false;

/**
 * A small hash router. The URL is the source of truth (`#/devices/tv-1`), so a deep route
 * survives a reload and the browser's own Back button works. Route components load on demand
 * and are cached once imported, by loader: routes that load one screen share it.
 *
 * The history entry carries an index, which tells the in-app back button whether it can go
 * back to the previous page or must fall back to the route's parent (a deep link opened in a
 * fresh tab has nothing to return to).
 *
 * A screen with unsaved changes registers a leave guard ({@link guardUnsavedChanges}). Leaving it
 * then waits for the user's answer (`leavePending`): `navigate()` and `back()` ask first,
 * a link or the browser's Back and Forward have the address put back while the user is asked,
 * and a reload or a closed tab gets the browser's own prompt. While the screen saves them,
 * leaving waits for the save instead, without asking; then it goes on, or asks if the changes
 * are still unsaved.
 */
export class Router {
  path = $state('/');
  status = $state<RouterStatus>('idle');
  route = $state.raw<AppRoute | null>(null);
  params = $state<RouteParams>({});
  component = $state.raw<RouteComponent | null>(null);
  error = $state.raw<unknown>(null);
  navigation = $state.raw<NavigationEvent>({ id: 0, kind: 'initial', scroll: null });
  /** The way out the user took while a form had unsaved changes, run on "Discard". */
  private pendingLeave = $state.raw<(() => void) | null>(null);
  /** The way out the user took while the form was saved, run once the save ends. */
  private heldLeave: (() => void) | null = null;

  private readonly routeTable: readonly AppRoute[];
  private readonly redirectTable: readonly Redirect[];
  private readonly notFound: AppRoute;
  private readonly cache = new WeakMap<RouteLoader, RouteComponent>();
  private readonly scrollByIndex: Record<number, number> = {};
  private loadToken = 0;
  private targetPath: string | null = null;
  private currentIndex = 0;
  private started = false;
  private leaveGuards = $state.raw<LeaveGuard[]>([]);
  /** Set once the user chose to discard, until the next screen opens. */
  private discarding = false;
  /** Set while the address of a held change is being put back. */
  private restoring = false;

  constructor(options: RouterOptions = {}) {
    this.routeTable = options.routes ?? routes;
    this.redirectTable = options.redirects ?? redirects;
    this.notFound = options.notFound ?? notFoundRoute;
  }

  start(): void {
    if (this.started) {
      return;
    }
    this.started = true;

    if ('scrollRestoration' in window.history) {
      window.history.scrollRestoration = 'manual';
    }

    const storedIndex = readHistoryIndex();
    if (storedIndex >= 0) {
      this.currentIndex = storedIndex;
    } else {
      this.currentIndex = 0;
      this.writeHistoryState(0);
    }

    window.addEventListener('hashchange', this.handleHashChange);
    window.addEventListener('popstate', this.handlePopState);
    window.addEventListener('beforeunload', this.handleBeforeUnload);
    void this.open(this.currentLocation(), 'initial');
  }

  stop(): void {
    if (!this.started) {
      return;
    }
    this.started = false;
    window.removeEventListener('hashchange', this.handleHashChange);
    window.removeEventListener('popstate', this.handlePopState);
    window.removeEventListener('beforeunload', this.handleBeforeUnload);
  }

  /**
   * Navigates to a path, pushing a history entry unless `replace` is set. `keepFocus` leaves the
   * focus and the scroll where they are, for a screen that shows another tab of itself. While a
   * form has unsaved changes it asks first and resolves at once; "Discard" navigates then.
   */
  async navigate(
    to: string,
    options: { readonly replace?: boolean; readonly keepFocus?: boolean } = {},
  ): Promise<void> {
    const path = normalizePath(to);
    if (path !== this.path && this.mustAsk()) {
      this.holdLeave(() => void this.navigate(to, options));
      return;
    }
    const replace = options.replace ?? false;
    if (!replace) {
      this.saveScroll();
    }
    this.pushHistory(path, replace ? this.currentIndex : this.currentIndex + 1, replace);
    await this.open(path, replace ? 'replace' : 'push', options.keepFocus);
  }

  /**
   * Does something that takes the user away from what the screen shows, such as another Hub. While a
   * form has unsaved changes it asks first; "Discard" does it then.
   */
  leave(action: () => void): void {
    if (this.mustAsk()) this.holdLeave(action);
    else action();
  }

  /**
   * Goes back to where the user came from. With no in-app history (a deep link opened in a
   * fresh tab or after a reload) it replaces the current entry with `fallback`.
   */
  back(fallback?: string): void {
    if (this.currentIndex > 0) {
      if (this.mustAsk()) this.holdLeave(() => window.history.back());
      else window.history.back();
      return;
    }
    if (fallback !== undefined) {
      void this.navigate(fallback, { replace: true });
    }
  }

  /**
   * Makes leaving the current screen ask "Discard changes?" while `dirty()` is true, or wait
   * while `saving()` is, until the returned function removes the guard. Screens use
   * {@link guardUnsavedChanges}.
   */
  addLeaveGuard(
    dirty: () => boolean,
    { holdsPush = false, saving = notSaving }: LeaveGuardOptions = {},
  ): () => void {
    const guard: LeaveGuard = { dirty, holdsPush, saving };
    // Screens add theirs from an effect, which must not come to depend on the list.
    this.leaveGuards = [...untrack(() => this.leaveGuards), guard];
    return () => {
      this.leaveGuards = untrack(() => this.leaveGuards).filter((other) => other !== guard);
      // The screen went while it saved (another activity, a sign-in): the way out held for it
      // goes now, after the screen's teardown, and not on a later screen.
      if (this.heldLeave !== null) queueMicrotask(() => this.saveEnded());
    };
  }

  /** True while the current screen's form has unsaved changes (a leave guard says so). */
  get unsavedChanges(): boolean {
    return this.leaveGuards.some((guard) => guard.dirty());
  }

  /** True while the current screen saves its changes (a leave guard says so). */
  get saving(): boolean {
    return this.leaveGuards.some((guard) => guard.saving());
  }

  /** True once the user took a way out while the screen saves: it is taken when the save ends. */
  get leaveHeld(): boolean {
    return this.heldLeave !== null;
  }

  /** True while the current screen has unsaved changes that a push to the remotes would carry. */
  get pushHeld(): boolean {
    return this.leaveGuards.some((guard) => guard.holdsPush && guard.dirty());
  }

  /** True while the user is asked whether to discard unsaved changes. */
  get leavePending(): boolean {
    return this.pendingLeave !== null;
  }

  /**
   * A save of the current screen ended (its guard's `saving()` turned false): a way out held
   * meanwhile goes on, or asks "Discard changes?" if the changes are still unsaved.
   */
  saveEnded(): void {
    const leave = this.heldLeave;
    if (leave === null || this.saving) return;
    this.heldLeave = null;
    if (this.mustAsk()) this.pendingLeave = leave;
    else leave();
  }

  /** "Discard": leaves the way the user asked to. */
  confirmLeave(): void {
    const leave = this.pendingLeave;
    this.pendingLeave = null;
    if (leave === null) return;
    this.discarding = true;
    leave();
  }

  /** "Keep editing": stays on the screen; the address is already back. */
  cancelLeave(): void {
    this.pendingLeave = null;
  }

  /** Re-runs the current route without its cached component, for the error retry button. */
  async retry(): Promise<void> {
    if (this.route !== null) {
      this.cache.delete(this.route.load);
    }
    this.component = null;
    await this.open(this.path, 'replace');
  }

  /** Loads a path. Public so tests and the shell can restore a route without a click. */
  async open(rawPath: string, kind: NavigationKind = 'push', keepFocus = false): Promise<void> {
    // Another move went through: a way out held for a save is not taken any more.
    this.heldLeave = null;
    const path = normalizePath(rawPath);
    this.targetPath = path;
    const token = (this.loadToken += 1);
    this.error = null;

    const resolution = resolvePath(path, this.routeTable, this.redirectTable);

    if (resolution.kind === 'redirect') {
      await this.navigate(resolution.to, { replace: true });
      return;
    }

    this.path = path;
    this.discarding = false;
    this.navigation = {
      id: this.navigation.id + 1,
      kind,
      scroll:
        kind === 'pop'
          ? (this.scrollByIndex[this.currentIndex] ?? 0)
          : kind === 'initial'
            ? null
            : 0,
      ...(keepFocus && { keepFocus }),
    };

    if (resolution.kind === 'not-found') {
      this.route = this.notFound;
      this.params = {};
      await this.loadRoute(this.notFound, token, 'not-found');
      return;
    }

    this.route = resolution.route;
    this.params = resolution.params;
    this.canonicalizeAddress(path);
    await this.loadRoute(resolution.route, token, 'ready');
  }

  /**
   * A legacy address that already names a route (`#activities`) keeps working, but the address
   * bar is rewritten to the canonical form (`#/activities`) so bookmarks stay uniform. Replaces
   * the entry: no extra history step. Only the path is rewritten; a query string is kept.
   */
  private canonicalizeAddress(path: string): void {
    if (!this.started) return;
    const hash = window.location.hash;
    const queryStart = hash.indexOf('?');
    const target = `#${path}${queryStart === -1 ? '' : hash.slice(queryStart)}`;
    if (hash === target) return;
    const state = historyStateBase();
    state['harmonyRouterIndex'] = this.currentIndex;
    window.history.replaceState(state, '', target);
  }

  private async loadRoute(
    route: AppRoute,
    token: number,
    readyStatus: 'ready' | 'not-found',
  ): Promise<void> {
    const cached = this.cache.get(route.load);
    if (cached !== undefined) {
      this.component = cached;
      this.status = readyStatus;
      return;
    }

    this.component = null;
    this.status = 'loading';

    try {
      const module = await route.load();
      if (token !== this.loadToken) {
        return;
      }
      // A screen that declares no props ignores `params`, so both kinds render as a screen that
      // takes them.
      const screen = module.default as RouteComponent;
      this.cache.set(route.load, screen);
      this.component = screen;
      this.status = readyStatus;
    } catch (error) {
      if (token !== this.loadToken) {
        return;
      }
      this.error = error;
      this.status = 'error';
    }
  }

  private readonly handleHashChange = (): void => {
    this.syncLocation('push');
  };

  private readonly handlePopState = (): void => {
    // A click on a hash link also fires popstate in some browsers (jsdom included), because it
    // creates a history entry. Only a different stored index means the user went back or forward.
    const storedIndex = readHistoryIndex();
    const traversed = storedIndex >= 0 && storedIndex !== this.currentIndex;
    this.syncLocation(traversed ? 'pop' : 'push');
  };

  private readonly handleBeforeUnload = (event: BeforeUnloadEvent): void => {
    // A reload or a closed tab would also cut a save short: the browser asks then too.
    if (!this.mustAsk()) return;
    event.preventDefault();
    // Chrome and Edge before 119, still in the build targets, prompt only on returnValue.
    event.returnValue = '';
  };

  private mustAsk(): boolean {
    return !this.discarding && this.unsavedChanges;
  }

  /** Asks whether to discard the unsaved changes, or waits for the save that carries them. */
  private holdLeave(leave: () => void): void {
    if (this.saving) this.heldLeave = leave;
    else this.pendingLeave = leave;
  }

  private syncLocation(kind: 'push' | 'pop'): void {
    const path = normalizePath(this.currentLocation());
    const storedIndex = readHistoryIndex();

    if (this.restoring) {
      // Until the address is back, the events still report the held change (a link click
      // fires popstate and hashchange).
      if (path !== this.targetPath) return;
      this.restoring = false;
    } else if (path !== this.targetPath && this.mustAsk()) {
      this.holdLocation(path, storedIndex);
      return;
    }

    if (path !== this.targetPath) {
      // Remember where the page we are leaving was scrolled, for the next Back.
      this.saveScroll();
    }

    if (storedIndex >= 0) {
      this.currentIndex = storedIndex;
    } else if (kind === 'push') {
      // A plain hash link (or an outside script) changed the URL: give the new entry an index.
      this.currentIndex += 1;
      this.writeHistoryState(this.currentIndex);
    }

    if (path === this.targetPath) {
      return;
    }
    void this.open(path, kind);
  }

  /**
   * The address already changed (a link, the browser's Back or Forward): put it back while the
   * user is asked, so "Keep editing" leaves the URL and the history as they were. "Discard" then
   * repeats the move: the same history step, or a new entry for a link.
   */
  private holdLocation(path: string, storedIndex: number): void {
    this.restoring = true;
    // Same test as handlePopState: an entry with another index was reached through history.
    if (storedIndex >= 0 && storedIndex !== this.currentIndex) {
      const delta = storedIndex - this.currentIndex;
      window.history.go(-delta);
      this.holdLeave(() => window.history.go(delta));
    } else {
      // A link or a typed address added an entry without an index, after the current one.
      window.history.back();
      this.holdLeave(() => void this.navigate(path));
    }
  }

  private saveScroll(): void {
    this.scrollByIndex[this.currentIndex] = window.scrollY;
  }

  private currentLocation(): string {
    return window.location.hash;
  }

  private pushHistory(path: string, index: number, replace: boolean): void {
    const state = historyStateBase();
    state['harmonyRouterIndex'] = index;
    const url = `#${path}`;
    if (replace) {
      window.history.replaceState(state, '', url);
    } else {
      window.history.pushState(state, '', url);
    }
    this.currentIndex = index;
  }

  private writeHistoryState(index: number): void {
    const state = historyStateBase();
    state['harmonyRouterIndex'] = index;
    window.history.replaceState(state, '');
  }
}

export function createRouter(options: RouterOptions = {}): Router {
  return new Router(options);
}

/** Makes the router available to the screens below the calling component (the app shell). */
export function setRouterContext(router: Router): void {
  setContext(ROUTER_CONTEXT, router);
}

/**
 * The app router, from a screen or any component under the shell: read `params` or call
 * `navigate()` and `back()`. Throws when no shell provided one.
 */
export function getRouter(): Router {
  const router = getContext<Router | undefined>(ROUTER_CONTEXT);
  if (router === undefined) throw new Error('getRouter() needs the app shell above it.');
  return router;
}

/**
 * Makes leaving the calling screen ask "Discard changes?" while `dirty()` is true, or wait while
 * `options.saving()` is. Call it while the screen initialises; the guard goes away with the
 * screen.
 */
export function guardUnsavedChanges(dirty: () => boolean, options?: LeaveGuardOptions): void {
  const router = getRouter();
  $effect(() => router.addLeaveGuard(dirty, options));
  const saving = options?.saving;
  if (saving) {
    // Runs once the save's state has settled, its stored changes no longer dirty.
    $effect(() => {
      if (!saving()) untrack(() => router.saveEnded());
    });
  }
}
