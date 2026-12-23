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

    // The first load of the Remote screen's module in this worker may take more than the default
    // second on a loaded machine: the test is about the route, not that load time.
    await vi.waitFor(() => expect(app.status).toBe('ready'), { timeout: 5000 });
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
    expect(app.route?.name).toBe('settings-integrations');
    expect(app.params).toEqual({});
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

describe('Router leave guards', () => {
  async function started(): Promise<Router> {
    const app = create();
    app.start();
    await vi.waitFor(() => expect(app.status).toBe('ready'));
    return app;
  }

  let removeGuard: () => void;

  /** An in-app history: Devices, then a device page holding the form. */
  async function onForm(): Promise<Router> {
    const app = await started();
    await app.navigate('/devices');
    await app.navigate('/devices/tv-1');
    removeGuard = app.addLeaveGuard(() => true);
    return app;
  }

  it('navigates without asking while the form has no unsaved changes', async () => {
    const app = await started();
    app.addLeaveGuard(() => false);

    await app.navigate('/devices');

    expect(app.leavePending).toBe(false);
    expect(app.path).toBe('/devices');
  });

  it('says whether the screen has unsaved changes, from its leave guards', async () => {
    const app = await started();
    let dirty = false;
    const remove = app.addLeaveGuard(() => dirty);
    expect(app.unsavedChanges).toBe(false);

    dirty = true;
    expect(app.unsavedChanges).toBe(true);
    remove();
    expect(app.unsavedChanges).toBe(false);
  });

  it('holds Push back only for unsaved changes that go to the remotes', async () => {
    const app = await started();
    let hubName = false;
    let remote = false;
    app.addLeaveGuard(() => hubName);
    app.addLeaveGuard(() => remote, { holdsPush: true });

    hubName = true;
    expect(app.unsavedChanges).toBe(true);
    expect(app.pushHeld).toBe(false);
    remote = true;
    expect(app.pushHeld).toBe(true);
  });

  it('waits for a save without asking, then leaves once the changes are stored', async () => {
    const app = await started();
    await app.navigate('/devices/tv-1');
    let dirty = true;
    let saving = true;
    app.addLeaveGuard(() => dirty, { holdsPush: true, saving: () => saving });
    expect(app.saving).toBe(true);
    // Until the Hub stores them, a push would not carry them.
    expect(app.pushHeld).toBe(true);
    const unload = new Event('beforeunload', { cancelable: true });
    window.dispatchEvent(unload);
    // A reload would cut the save short.
    expect(unload.defaultPrevented).toBe(true);

    await app.navigate('/settings');
    expect(app.leavePending).toBe(false);
    expect(app.path).toBe('/devices/tv-1');
    // Another way out replaces the one held.
    await app.navigate('/remote');

    dirty = saving = false;
    app.saveEnded();
    await vi.waitFor(() => expect(app.path).toBe('/remote'));
    expect(app.leavePending).toBe(false);
  });

  it('asks once a save ends with the changes still unsaved, and leaves nothing held', async () => {
    const app = await started();
    await app.navigate('/devices/tv-1');
    let saving = true;
    app.addLeaveGuard(() => true, { saving: () => saving });
    window.location.hash = '#/settings';
    await vi.waitFor(() => expect(window.location.hash).toBe('#/devices/tv-1'));
    expect(app.leavePending).toBe(false);

    // The save failed, or the form changed while it ran.
    saving = false;
    app.saveEnded();
    expect(app.leavePending).toBe(true);
    app.cancelLeave();
    app.saveEnded();
    expect(app.leavePending).toBe(false);
    expect(app.path).toBe('/devices/tv-1');
  });

  it('waits for every save of the screen before it lets a way out go', async () => {
    const app = await started();
    await app.navigate('/settings/network');
    let ethernet = true;
    let country = true;
    app.addLeaveGuard(() => ethernet, { saving: () => ethernet });
    app.addLeaveGuard(() => true, { saving: () => country });
    await app.navigate('/remote');

    ethernet = false;
    app.saveEnded();
    expect(app.leavePending).toBe(false);
    expect(app.path).toBe('/settings/network');
    country = false;
    app.saveEnded();
    expect(app.leavePending).toBe(true);
  });

  it('lets a held way out go when its screen goes during the save, and not on a later screen', async () => {
    const app = await started();
    await app.navigate('/remote');
    const remove = app.addLeaveGuard(() => true, { saving: () => true });
    await app.navigate('/devices');
    expect(app.path).toBe('/remote');

    // The activity turned off: the editor went with its save still running.
    remove();
    await vi.waitFor(() => expect(app.path).toBe('/devices'));

    await app.navigate('/settings/hub');
    app.addLeaveGuard(() => false, { saving: () => false });
    app.saveEnded();
    await Promise.resolve();
    expect(app.path).toBe('/settings/hub');
  });

  it('drops a held way out once another move goes through', async () => {
    const app = await started();
    await app.navigate('/remote');
    let saving = true;
    const remove = app.addLeaveGuard(() => true, { saving: () => saving });
    await app.navigate('/devices');
    saving = false;
    remove();
    await app.open('/settings');
    await Promise.resolve();

    expect(app.path).toBe('/settings');
  });

  it('asks before navigating away, and stays on "Keep editing"', async () => {
    const app = await onForm();

    await app.navigate('/settings');
    expect(app.leavePending).toBe(true);
    expect(app.path).toBe('/devices/tv-1');
    expect(window.location.hash).toBe('#/devices/tv-1');

    app.cancelLeave();
    expect(app.leavePending).toBe(false);
    expect(app.path).toBe('/devices/tv-1');
  });

  it('asks before an action that leaves the screen, and does it only on "Discard"', async () => {
    const app = await onForm();
    const action = vi.fn();
    app.leave(action);
    expect(app.leavePending).toBe(true);
    app.cancelLeave();
    expect(action).not.toHaveBeenCalled();

    app.leave(action);
    app.confirmLeave();
    expect(action).toHaveBeenCalledOnce();
  });

  it('navigates on "Discard", then asks again on the next screen', async () => {
    const app = await onForm();

    await app.navigate('/settings');
    app.confirmLeave();

    await vi.waitFor(() => expect(app.path).toBe('/settings'));
    expect(window.location.hash).toBe('#/settings');
    await app.navigate('/remote');
    expect(app.leavePending).toBe(true);
  });

  it('stops asking once the guard is removed', async () => {
    const app = await started();
    const remove = app.addLeaveGuard(() => true);

    remove();
    await app.navigate('/devices');

    expect(app.leavePending).toBe(false);
    expect(app.path).toBe('/devices');
  });

  it('asks before the in-app Back goes through the history', async () => {
    const app = await onForm();
    const back = vi.spyOn(window.history, 'back');

    app.back('/devices');
    expect(app.leavePending).toBe(true);
    expect(back).not.toHaveBeenCalled();

    app.confirmLeave();
    expect(back).toHaveBeenCalledTimes(1);
    await vi.waitFor(() => expect(app.path).toBe('/devices'));
  });

  it('asks before the Back fallback of a deep link', async () => {
    const app = await started();
    app.addLeaveGuard(() => true);

    app.back('/devices');
    expect(app.leavePending).toBe(true);
    expect(app.path).toBe('/remote');

    app.confirmLeave();
    await vi.waitFor(() => expect(app.path).toBe('/devices'));
  });

  it('puts the address back after the browser Back, and keeps it on "Keep editing"', async () => {
    const app = await onForm();

    window.history.back();
    await vi.waitFor(() => expect(app.leavePending).toBe(true));
    await vi.waitFor(() => expect(window.location.hash).toBe('#/devices/tv-1'));

    app.cancelLeave();
    expect(app.path).toBe('/devices/tv-1');

    // The history is as it was: Back still leads to Devices once the form is left.
    window.history.back();
    await vi.waitFor(() => expect(app.leavePending).toBe(true));
    await vi.waitFor(() => expect(window.location.hash).toBe('#/devices/tv-1'));
    app.confirmLeave();
    await vi.waitFor(() => expect(app.path).toBe('/devices'));
    expect(window.location.hash).toBe('#/devices');
    expect(app.navigation.kind).toBe('pop');
  });

  it('puts the address back after a link, and follows it on "Discard"', async () => {
    const app = await onForm();
    const length = window.history.length;

    window.location.hash = '#/settings';
    await vi.waitFor(() => expect(app.leavePending).toBe(true));
    await vi.waitFor(() => expect(window.location.hash).toBe('#/devices/tv-1'));
    expect(app.path).toBe('/devices/tv-1');

    app.confirmLeave();
    await vi.waitFor(() => expect(app.path).toBe('/settings'));
    expect(window.location.hash).toBe('#/settings');
    expect(window.history.length).toBe(length + 1);

    // Back returns to the form page, not to a leftover entry. The screen took its guard along.
    removeGuard();
    window.history.back();
    await vi.waitFor(() => expect(app.path).toBe('/devices/tv-1'));
  });

  it('asks the browser to confirm a reload or a closed tab only with unsaved changes', async () => {
    const app = await started();
    let dirty = false;
    app.addLeaveGuard(() => dirty);
    const unload = (): Event => {
      const event = new Event('beforeunload', { cancelable: true });
      window.dispatchEvent(event);
      return event;
    };

    expect(unload().defaultPrevented).toBe(false);
    dirty = true;
    expect(unload().defaultPrevented).toBe(true);
  });
});
