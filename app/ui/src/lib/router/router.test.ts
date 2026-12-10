import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { createRouter, type Router, type RouterOptions } from './router.svelte';
import { notFoundRoute } from './routes';

let router: Router | undefined;

function create(options: RouterOptions = {}): Router {
  router = createRouter(options);
  return router;
}

beforeEach(() => {
  window.history.replaceState(null, '', '#/');
});

afterEach(() => {
  router?.stop();
  router = undefined;
  vi.restoreAllMocks();
});

describe('Router', () => {
  it('opens the Remote tab from the root address', async () => {
    const app = create();
    app.start();

    await vi.waitFor(() => expect(app.status).toBe('ready'));
    expect(app.path).toBe('/remote');
    expect(app.route?.name).toBe('remote');
  });

  it('restores a deep route after a reload', async () => {
    window.history.replaceState(null, '', '#/devices/tv-1/commands?tab=remote');
    const app = create();
    app.start();

    await vi.waitFor(() => expect(app.status).toBe('ready'));
    expect(app.path).toBe('/devices/tv-1/commands');
    expect(app.route?.name).toBe('device-commands');
    expect(app.params).toEqual({ id: 'tv-1' });
    expect(app.component).toBeTruthy();
  });

  it('rewrites a legacy address to the canonical form in place', async () => {
    window.history.replaceState(null, '', '#activities');
    const length = window.history.length;
    const app = create();
    app.start();

    await vi.waitFor(() => expect(app.status).toBe('ready'));
    expect(app.route?.name).toBe('activities');
    expect(window.location.hash).toBe('#/activities');
    expect(window.history.length).toBe(length);
  });

  it('keeps the query string when it rewrites the address', async () => {
    window.history.replaceState(null, '', '#/devices/tv-1/?tab=commands');
    const app = create();
    app.start();

    await vi.waitFor(() => expect(app.status).toBe('ready'));
    expect(window.location.hash).toBe('#/devices/tv-1?tab=commands');
  });

  it('navigates to a route and exposes its parameters', async () => {
    const app = create();
    await app.navigate('/activities/sunset/edit');

    expect(app.path).toBe('/activities/sunset/edit');
    expect(app.route?.name).toBe('activity-editor');
    expect(app.params).toEqual({ id: 'sunset' });
    expect(app.status).toBe('ready');
  });

  it('keeps the URL in sync with navigation', async () => {
    const app = create();
    await app.navigate('/settings/remotes/2');

    expect(window.location.hash).toBe('#/settings/remotes/2');
  });

  it('follows a hash change made outside the router', async () => {
    const app = create();
    app.start();
    await vi.waitFor(() => expect(app.status).toBe('ready'));

    window.location.hash = '#/activities';
    await vi.waitFor(() => expect(app.path).toBe('/activities'));
    expect(app.route?.name).toBe('activities');
  });

  it('redirects an old route and replaces the address', async () => {
    const app = create();
    await app.navigate('/setup/mqtt');

    expect(app.path).toBe('/settings/integrations');
    expect(app.route?.name).toBe('settings-section');
    expect(app.params).toEqual({ section: 'integrations' });
    expect(window.location.hash).toBe('#/settings/integrations');
  });

  it('shows the not-found route for an unknown address', async () => {
    const app = create();
    await app.navigate('/nope');

    expect(app.status).toBe('not-found');
    expect(app.route?.name).toBe(notFoundRoute.name);
    expect(app.component).toBeTruthy();
  });

  it('goes back through the browser history after an in-app navigation', async () => {
    const app = create();
    app.start();
    await vi.waitFor(() => expect(app.status).toBe('ready'));

    const back = vi.spyOn(window.history, 'back').mockImplementation(() => {});
    await app.navigate('/devices');

    app.back('/remote');
    expect(back).toHaveBeenCalledTimes(1);
  });

  it('falls back to the parent on a deep link with no history', async () => {
    const app = create();
    app.start();
    await vi.waitFor(() => expect(app.status).toBe('ready'));

    const back = vi.spyOn(window.history, 'back').mockImplementation(() => {});
    app.back('/remote');

    expect(back).not.toHaveBeenCalled();
    await vi.waitFor(() => expect(app.path).toBe('/remote'));
  });

  it('reaches the error state and can retry the load', async () => {
    let fail = true;
    const remoteModule = () => import('../../features/remote/RemoteScreen.svelte');
    const app = create({
      routes: [
        {
          name: 'remote',
          pattern: '/remote',
          titleKey: 'nav.remote',
          load: async () => {
            if (fail) {
              throw new Error('chunk failed');
            }
            return remoteModule();
          },
        },
      ],
      redirects: [],
    });

    await app.open('/remote');
    expect(app.status).toBe('error');
    expect(app.error).toBeInstanceOf(Error);

    fail = false;
    await app.retry();
    expect(app.status).toBe('ready');
  });
});
