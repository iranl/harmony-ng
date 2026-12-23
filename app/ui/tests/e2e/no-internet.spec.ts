import { expect, test, type Page } from '@playwright/test';
import { a11yHub } from './support/a11y-hub.ts';
import { overlays, screens } from './support/screens.ts';

/**
 * Cuts the internet and lists the addresses asked for outside the page's own origin, which the Hub
 * serves (README.md, "Offline rule"). What the Content-Security-Policy refuses is listed too.
 */
async function cutInternet(page: Page, origin: string): Promise<string[]> {
  const outside = (url: URL) =>
    /^(http|ws)s?:$/.test(url.protocol) && url.host !== new URL(origin).host;
  const asked: string[] = [];
  const note = (address: string) => {
    if (outside(new URL(address))) asked.push(address);
  };
  page.on('request', (request) => note(request.url()));
  page.on('websocket', (socket) => note(socket.url()));
  await page.route(outside, (route) => route.abort('internetdisconnected'));
  return asked;
}

let asked: string[];
test.beforeEach(async ({ page, baseURL }) => {
  await a11yHub(page);
  asked = await cutInternet(page, baseURL!);
});

/** Leaves the screen a moment once the network is idle, for a request it makes late. */
async function expectNothingAsked(page: Page): Promise<void> {
  await page.waitForLoadState('networkidle');
  await page.waitForTimeout(1000);
  expect(asked).toEqual([]);
}

for (const [screen, text] of Object.entries(screens)) {
  test(`${screen} loads nothing from the internet`, async ({ page }) => {
    await page.goto(`/#${screen}`);
    await expect(page.getByText(text).first()).toBeVisible();
    await expectNothingAsked(page);
  });
}

for (const { screen, button, name, role } of overlays) {
  test(`${screen} with ${name} open loads nothing from the internet`, async ({ page }) => {
    await page.goto(`/#${screen}`);
    await page.getByRole('button', { name: button, exact: true }).click();
    await expect(page.getByRole(role ?? 'dialog')).toHaveAccessibleName(name);
    await expectNothingAsked(page);
  });
}

const github = (repository: string, branch: string) => [
  `https://cdn.jsdelivr.net/gh/${repository}@${branch}/`,
  `https://raw.githubusercontent.com/${repository}/${branch}/`,
];
const githubTree = (repository: string) => [
  `https://api.github.com/repos/${repository}/git/trees/`,
];

/**
 * The online catalogues, the only addresses outside the Hub the app may ask for: each from its
 * `screen` after `path`, once its `ask` button is pressed. `failure` is what the screen then says
 * with the internet cut.
 */
const catalogues: {
  name: string;
  screen: string;
  path?: (page: Page) => Promise<unknown>;
  ask: string | RegExp;
  from: string[];
  failure: string | RegExp;
}[] = [
  {
    name: 'the device templates',
    screen: '/devices/new',
    ask: /^From a template/,
    from: github('Harmony-NG/harmony-ng-plugins', 'main'),
    failure: /^The templates could not be downloaded/,
  },
  {
    name: 'the Harmony archive',
    screen: '/devices/2001/commands/add/ir',
    path: (page) => page.getByRole('tab', { name: 'Harmony archive' }).click(),
    ask: 'Search the archive',
    from: github('pickysysadmin/logitech-harmony-ir-archive', 'main'),
    failure: 'Failed to fetch',
  },
  ...[
    { name: 'Flipper-IRDB', from: githubTree('Lucaslhm/Flipper-IRDB') },
    { name: 'probonopd/irdb', from: github('probonopd/irdb', 'master') },
    { name: 'LIRC (lirc-remotes)', from: githubTree('probonopd/lirc-remotes') },
    { name: 'SmartIR', from: github('smartHomeHub/SmartIR', 'master') },
  ].map(({ name, from }) => ({
    name,
    screen: '/devices/2001/commands/add/ir',
    path: async (page: Page) => {
      await page.getByRole('tab', { name: 'Community databases' }).click();
      await page.getByRole('combobox', { name: 'Database' }).selectOption(name);
    },
    ask: 'Search',
    from,
    failure: 'Failed to fetch',
  })),
  {
    name: 'the icon catalogue',
    screen: '/settings/icons',
    ask: 'Refresh catalog',
    from: ['https://raw.githubusercontent.com/Harmony-NG/icon-catalog/main/'],
    failure: /^Could not load icon catalog/,
  },
  {
    name: 'the icon catalogue of the picker',
    screen: '/settings/icons',
    path: async (page) => {
      await page.getByRole('button', { name: 'Add custom icon' }).click();
      await page.getByRole('tab', { name: 'Online' }).click();
    },
    ask: 'Search online icons',
    from: ['https://raw.githubusercontent.com/Harmony-NG/icon-catalog/main/'],
    failure: /^Could not load icon catalog/,
  },
];

for (const { name, screen, path, ask, from, failure } of catalogues) {
  test(`${screen} asks for ${name} only on demand, and draws without it`, async ({ page }) => {
    await page.goto(`/#${screen}`);
    await path?.(page);
    const button = page.getByRole('button', { name: ask, exact: true });
    await expect(button).toBeVisible();
    await expectNothingAsked(page);

    await button.click();
    await expect(page.getByText(failure).first()).toBeVisible();
    await expect(page.getByRole('heading', { level: 1 })).toBeVisible();
    expect(asked).not.toEqual([]);
    expect(asked.filter((address) => !from.some((base) => address.startsWith(base)))).toEqual([]);
  });
}
