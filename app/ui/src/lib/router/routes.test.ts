/// <reference types="node" />
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';
import {
  galleryEnabled,
  notFoundRoute,
  redirects,
  resolvePath,
  routes,
  type AppRoute,
} from './routes';

function routeNamed(name: string) {
  const route = routes.find((candidate) => candidate.name === name);
  if (route === undefined) {
    throw new Error(`Route ${name} is missing from the table`);
  }
  return route;
}

describe('route table', () => {
  it('resolves the four tab routes', () => {
    for (const tab of ['remote', 'activities', 'devices', 'settings'] as const) {
      const resolution = resolvePath(`/${tab}`);
      expect(resolution.kind).toBe('route');
      if (resolution.kind === 'route') {
        expect(resolution.route.name).toBe(tab);
        expect(resolution.params).toEqual({});
      }
    }
  });

  it('keeps to admins the pages whose calls the Hub refuses to the user role', () => {
    const adminOnly = routes.filter((route) => route.adminOnly).map((route) => route.name);

    expect(adminOnly.sort()).toEqual([
      'activity-copy',
      'activity-editor',
      'activity-new',
      'bt-remote',
      'bt-remote-activity',
      'capture-monitor',
      'combine-devices',
      'device-command-add',
      'device-command-add-view',
      'device-new',
      'device-new-commands',
      'device-new-plugin',
      'device-settings',
      'remote-buttons',
      'remote-buttons-activity',
      'remote-edit',
      'remote-plugins',
      'remote-settings',
      'settings-backup',
      'settings-bluetooth',
      'settings-hub',
      'settings-icons',
      'settings-integrations',
      'settings-network',
      'settings-plugin-setup',
      'settings-plugins',
      'settings-remotes',
      'settings-section',
      'settings-system',
      'settings-updates',
    ]);
  });

  it('widens the keys in every window, the lists and grids in an expanded one', () => {
    const names = (wide: AppRoute['wide']) =>
      routes.filter((route) => route.wide === wide).map((route) => route.name);
    expect(names(true)).toEqual(['remote', 'remote-edit', 'device-controls']);
    expect(names('expanded')).toEqual([
      'activities',
      'devices',
      'settings',
      'hidden-devices',
      'device',
      'device-commands',
      'settings-plugins',
      'settings-updates',
      'remote-settings',
      'remote-buttons',
      'remote-buttons-activity',
    ]);
  });

  it('makes every admin page a sub-page, whose top bar has Back for "Admin only"', () => {
    // The web remote's editor keeps the tabs, in the place of its remote.
    const pages = routes.filter(({ adminOnly, name }) => adminOnly && name !== 'remote-edit');
    for (const route of pages) {
      expect(route.subPage, route.name).toBe(true);
    }
  });

  it('resolves deep routes and their parameters', () => {
    const cases = [
      ['/activities/sunset/edit', 'activity-editor', { id: 'sunset' }],
      ['/activities/new', 'activity-new', {}],
      ['/activities/new/sunset', 'activity-copy', { from: 'sunset' }],
      ['/devices/new', 'device-new', {}],
      ['/devices/new/plugin/demo-tv', 'device-new-plugin', { plugin: 'demo-tv' }],
      ['/devices/new/type/commands/7', 'device-new-commands', { start: 'type', id: '7' }],
      ['/devices/hidden', 'hidden-devices', {}],
      ['/devices/tv-1', 'device', { id: 'tv-1' }],
      ['/devices/tv-1/commands', 'device-commands', { id: 'tv-1' }],
      ['/devices/tv-1/commands/add/bt', 'device-command-add', { id: 'tv-1', transport: 'bt' }],
      [
        '/devices/tv-1/commands/add/plugin:lgtv',
        'device-command-add',
        { id: 'tv-1', transport: 'plugin:lgtv' },
      ],
      [
        '/devices/tv-1/commands/add/ir/paste',
        'device-command-add-view',
        { id: 'tv-1', transport: 'ir', view: 'paste' },
      ],
      ['/devices/tools/ir-lab', 'ir-lab', {}],
      ['/devices/tools/bt-keyboard', 'bt-keyboard', {}],
      ['/devices/tools/capture', 'capture-monitor', {}],
      ['/settings/later', 'settings-section', { section: 'later' }],
      ['/settings/network', 'settings-network', {}],
      ['/settings/integrations', 'settings-integrations', {}],
      ['/settings/hub', 'settings-hub', {}],
      ['/settings/system', 'settings-system', {}],
      ['/settings/users', 'settings-users', {}],
      ['/settings/app', 'settings-app', {}],
      ['/settings/remotes', 'settings-remotes', {}],
      ['/settings/plugins', 'settings-plugins', {}],
      ['/settings/backup', 'settings-backup', {}],
      ['/settings/remotes/2', 'remote-settings', { slot: '2' }],
      ['/settings/bluetooth', 'settings-bluetooth', {}],
      ['/settings/remotes/b25', 'bt-remote', {}],
      ['/settings/remotes/b25/buttons/7', 'bt-remote-activity', { activity: '7' }],
      ['/settings/remotes/2/buttons', 'remote-buttons', { slot: '2' }],
      ['/settings/remotes/2/plugins', 'remote-plugins', { slot: '2' }],
      ['/settings/remotes/2/buttons/7', 'remote-buttons-activity', { slot: '2', activity: '7' }],
    ] as const;

    for (const [path, name, params] of cases) {
      const resolution = resolvePath(path);
      expect(resolution.kind).toBe('route');
      if (resolution.kind === 'route') {
        expect(resolution.route.name).toBe(name);
        expect(resolution.params).toEqual(params);
      }
    }
  });

  it('ignores a trailing slash and a query string', () => {
    const resolution = resolvePath('#/devices/tv-1/?tab=remote');
    expect(resolution.kind).toBe('route');
    if (resolution.kind === 'route') {
      expect(resolution.route.name).toBe('device');
    }
  });

  it('resolves the not-found screen', () => {
    const resolution = resolvePath('/does-not-exist');
    expect(resolution).toEqual({ kind: 'not-found', path: '/does-not-exist' });
    expect(notFoundRoute.load).toBeTypeOf('function');
  });

  it('keeps a parent address on every sub-page', () => {
    for (const route of routes.filter((candidate) => candidate.subPage === true)) {
      expect(route.parent).toBeDefined();
    }
  });

  it('exposes the gallery only in development and test builds', () => {
    expect(galleryEnabled).toBe(true);
    expect(routeNamed('gallery').pattern).toBe('/dev/gallery');
  });
});

describe('legacy android-app views', () => {
  const views = [
    ['activities', '/activities'],
    ['activity-remote', '/remote'],
    ['backup', '/settings/backup'],
    ['bluetooth', '/settings/bluetooth'],
    ['bt-keyboard', '/devices/tools/bt-keyboard'],
    ['control', '/devices'],
    ['hubs', '/settings/hubs'],
    ['ir', '/devices'],
    ['lab', '/devices/tools/ir-lab'],
    ['mqtt', '/settings/integrations'],
    ['network', '/settings/network'],
    ['overview', '/settings/system'],
    ['plugins', '/settings/plugins'],
    ['remotes', '/settings/remotes/b25'],
    ['rf-remote', '/settings/remotes'],
    ['system', '/settings/system'],
  ] as const;

  it.each(views)('opens the bare hash #%s at %s', (view, target) => {
    const resolution = resolvePath(`#${view}`);

    // `#activities` is already the new route: there is nothing to redirect.
    if (view === 'activities') {
      expect(resolution.kind).toBe('route');
      if (resolution.kind === 'route') {
        expect(resolution.route.name).toBe('activities');
        expect(resolution.route.pattern).toBe(target);
      }
      return;
    }

    expect(resolution).toEqual({ kind: 'redirect', to: target });
  });

  it('documents the legacy activities view even though its path did not change', () => {
    expect(redirects.some((redirect) => redirect.from === '/activities')).toBe(true);
  });
});

describe('legacy redirects', () => {
  it.each([
    ['/', '/remote'],
    ['/setup', '/settings'],
    ['/setup/activities', '/activities'],
    ['/setup/devices-studio', '/devices'],
    ['/setup/mqtt', '/settings/integrations'],
    ['/mqtt', '/settings/integrations'],
  ])('redirects %s to %s', (from, to) => {
    expect(resolvePath(from)).toEqual({ kind: 'redirect', to });
  });

  it.each([
    ['/setup/menu', '/settings'],
    ['/setup/harmony-search', '/devices'],
    ['/setup/ir-lab', '/devices/tools/ir-lab'],
    ['/setup/rf-remote', '/settings/remotes'],
    ['/setup/b25-remote', '/settings/remotes/b25'],
    ['/setup/bt-hosts', '/settings/bluetooth'],
    ['/setup/network', '/settings/network'],
    ['/setup/backup', '/settings/backup'],
    ['/setup/system', '/settings/system'],
    ['/setup/plugins', '/settings/plugins'],
    ['/setup/users', '/settings/users'],
    ['/setup/hubs', '/settings/hubs'],
  ])('redirects the old Setup section %s to %s', (from, to) => {
    expect(resolvePath(`#${from}`)).toEqual({ kind: 'redirect', to });
  });

  it('redirects every Setup section the previous web UI has', () => {
    // The ids of SETUP_ITEMS, plus the mobile menu: a new section there needs a redirect here.
    const source = readFileSync(
      resolve(process.cwd(), '../../frontend/src/views/setup/index.js'),
      'utf8',
    );
    const items = source.slice(source.indexOf('SETUP_ITEMS'), source.indexOf('];'));
    const ids = [...items.matchAll(/\{\s*id:\s*'([^']+)'/g)].map((match) => match[1]);
    expect(ids.length).toBeGreaterThan(10);

    for (const id of ['menu', ...ids]) {
      expect(resolvePath(`/setup/${id}`).kind, `/setup/${id}`).toBe('redirect');
    }
  });

  it('documents why every redirect exists', () => {
    for (const redirect of redirects) {
      expect(redirect.reason.length).toBeGreaterThan(0);
    }
  });
});

describe('lazy loading', () => {
  it.each([
    ['remote', 'RemoteScreen'],
    ['activities', 'ActivitiesScreen'],
    ['devices', 'DevicesScreen'],
    ['settings', 'SettingsScreen'],
  ])('loads the %s tab on demand', async (name) => {
    const route = routeNamed(name);
    expect(route.load).toBeTypeOf('function');

    const module = await route.load();
    expect(module.default).toBeTruthy();
  });

  it('opens a device on all three tabs with one screen, Back going to the list', async () => {
    const [device, commands, controls] = await Promise.all(
      ['device', 'device-commands', 'device-controls'].map(
        async (name) => (await routeNamed(name).load()).default,
      ),
    );

    expect(commands).toBe(device);
    expect(controls).toBe(device);
    expect(routeNamed('device-controls').parent).toBe('/devices');
    expect(routeNamed('device-commands').parent).toBe('/devices');
  });

  it("opens a device's settings, Back going to the device", () => {
    const route = routeNamed('device-settings');

    expect(resolvePath('/devices/7/settings')).toMatchObject({
      kind: 'route',
      route,
      params: { id: '7' },
    });
    expect(route.parent).toBe('/devices/:id');
  });

  it('opens the device wizard with one screen, from Devices or from a plugin', async () => {
    const [wizard, forPlugin] = await Promise.all(
      ['device-new', 'device-new-plugin'].map(
        async (name) => (await routeNamed(name).load()).default,
      ),
    );

    expect(forPlugin).toBe(wizard);
    expect(routeNamed('device-new-plugin').adminOnly).toBe(true);
  });

  it('gives each tab its own component', async () => {
    const tabs = ['remote', 'activities', 'devices', 'settings'];
    const components = await Promise.all(
      tabs.map(async (name) => (await routeNamed(name).load()).default),
    );

    expect(new Set(components).size).toBe(tabs.length);
  });
});
