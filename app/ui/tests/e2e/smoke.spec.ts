import { expect, test, type Page } from '@playwright/test';

type CspViolation = { directive: string; blockedURI: string };

const layouts = [
  { name: 'compact', width: 360, height: 800 },
  { name: 'medium', width: 768, height: 1024 },
  { name: 'expanded', width: 1024, height: 800 },
] as const;

/**
 * Records CSP violations and console errors from the first navigation on. `vite preview` has no
 * Hub, so the browser's own error for the failed `/ws` handshake is expected and left out. About
 * a second after that failure the Hub store probes `/health` (and, after two failed upgrades,
 * `/api/auth/me`) on its own timer; `vite preview` would answer 404, which the browser logs as an
 * error, so those routes answer like a Hub that is up.
 */
async function watchPageErrors(page: Page): Promise<() => Promise<void>> {
  await page.route('**/health', (route) =>
    route.fulfill({ json: { service: 'hub_daemon', status: 'ok' } }),
  );
  await page.route('**/api/auth/me', (route) => route.fulfill({ json: {} }));
  // The Devices tab reads the inventory: one device, for the deep link below.
  await page.route('**/api/inventory', (route) =>
    route.fulfill({ json: { devices: [{ id: 'tv-1', name: 'TV', type: 'IR', commands: [] }] } }),
  );
  // The device page's remote reads the saved layouts: none.
  await page.route('**/api/ui-remote-layout', (route) =>
    route.fulfill({ json: { ok: true, layouts: {} } }),
  );
  // The Activities tab reads its list: a Hub without activities.
  await page.route('**/api/activities', (route) =>
    route.fulfill({ json: { activities: [], currentId: '-1', state: 0 } }),
  );
  const consoleErrors: string[] = [];
  page.on('console', (message) => {
    const text = message.text();
    if (message.type() === 'error' && !/WebSocket connection to '[^']*\/ws'/.test(text)) {
      consoleErrors.push(text);
    }
  });
  await page.addInitScript(() => {
    const violations: { directive: string; blockedURI: string }[] = [];
    Object.assign(window, { cspViolations: violations });
    window.addEventListener('securitypolicyviolation', (event) => {
      violations.push({ directive: event.effectiveDirective, blockedURI: event.blockedURI });
    });
  });

  return async () => {
    const violations = await page.evaluate(
      () => (window as unknown as { cspViolations: CspViolation[] }).cspViolations,
    );
    expect(violations).toEqual([]);
    expect(consoleErrors).toEqual([]);
  };
}

for (const layout of layouts) {
  test.describe(`${layout.name} layout`, () => {
    test.use({ viewport: { width: layout.width, height: layout.height } });

    test('switches tabs, opens a deep route, reloads and goes back', async ({ page }) => {
      const expectNoPageErrors = await watchPageErrors(page);
      await page.goto('/');

      await expect(page).toHaveURL(/#\/remote$/);
      await expect(page.getByRole('heading', { name: 'Remote' })).toBeVisible();

      const navigation = page.getByRole('navigation', { name: 'Primary' });
      if (layout.name === 'compact') {
        await expect(page.locator('.bottom-bar')).toBeVisible();
        await expect(page.locator('.nav-rail')).toHaveCount(0);
      } else {
        await expect(page.locator('.nav-rail')).toBeVisible();
        await expect(page.locator('.bottom-bar')).toHaveCount(0);
      }

      for (const tab of ['Activities', 'Devices', 'Settings', 'Remote']) {
        await navigation.getByRole('link', { name: tab }).click();
        const heading = page.getByRole('heading', { name: tab });
        await expect(heading).toBeVisible();
        await expect(heading).toBeFocused();
        await expect(page).toHaveTitle(`${tab} – Harmony-NG`);
        await expect(navigation.getByRole('link', { name: tab })).toHaveAttribute(
          'aria-current',
          'page',
        );
      }

      await navigation.getByRole('link', { name: 'Devices' }).click();
      await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();

      await page.goto('/#/devices/tv-1');
      // The device page titles itself with the device's name once the inventory is read.
      await expect(page.getByRole('heading', { name: 'TV', exact: true })).toBeVisible();
      // The top bar's Back: the remote's keypad has a Back key too.
      await expect(page.getByRole('banner').getByRole('button', { name: 'Back' })).toBeVisible();
      if (layout.name === 'compact') {
        await expect(page.locator('.bottom-bar')).toHaveCount(0);
      }

      await page.reload();
      await expect(page.getByRole('heading', { name: 'TV', exact: true })).toBeVisible();

      await page.getByRole('banner').getByRole('button', { name: 'Back' }).click();
      await expect(page).toHaveURL(/#\/devices$/);
      await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();

      await expectNoPageErrors();
    });
  });
}

test('names a tab icon for each scheme and a home-screen icon, which the app serves', async ({
  page,
}) => {
  await page.goto('/');
  const icons = await page
    .locator('link[rel="icon"], link[rel="apple-touch-icon"]')
    .evaluateAll((links) =>
      links.map((link) => [
        link.getAttribute('rel'),
        link.getAttribute('media'),
        link.getAttribute('href'),
      ]),
    );
  expect(icons).toEqual([
    ['icon', null, './icon.png'],
    ['icon', '(prefers-color-scheme: dark)', './icon-dark.png'],
    ['apple-touch-icon', null, './apple-touch-icon.png'],
  ]);
  for (const [, , href] of icons) {
    const icon = await page.request.get(new URL(href ?? '', page.url()).href);
    expect(icon.ok()).toBe(true);
    expect(icon.headers()['content-type']).toBe('image/png');
  }
});

test('draws the Harmony-NG mark at the top of the rail in the colours of each scheme', async ({
  page,
}) => {
  await page.setViewportSize({ width: 1024, height: 800 });
  await page.goto('/');
  const mark = page.locator('.nav-rail__mark svg');
  const fills = () =>
    mark.evaluate((svg) =>
      ['path', 'circle'].map((part) => getComputedStyle(svg.querySelector(part)!).fill),
    );

  // The letters take the text colour, the dot that of the brand image for the scheme.
  await page.emulateMedia({ colorScheme: 'light' });
  await expect.poll(fills).toEqual(['rgb(15, 23, 42)', 'rgb(237, 158, 32)']);
  await page.emulateMedia({ colorScheme: 'dark' });
  await expect.poll(fills).toEqual(['rgb(241, 245, 249)', 'rgb(242, 176, 54)']);

  // Forced colours: the whole mark in the system's text colour.
  await page.emulateMedia({ forcedColors: 'active' });
  const text = await page.evaluate(() => getComputedStyle(document.body).color);
  await expect.poll(fills).toEqual([text, text]);
});

for (const protocol of ['http', 'https']) {
  test(`allows a configured ${protocol} Hub origin through CSP`, async ({ page }) => {
    const hubUrl = `${protocol}://hub.example:8089/health`;
    await page.route(hubUrl, (route) =>
      route.fulfill({
        contentType: 'application/json',
        headers: { 'Access-Control-Allow-Origin': '*' },
        body: JSON.stringify({ service: 'hub_daemon', status: 'ok' }),
      }),
    );
    await page.goto('/');

    const health = await page.evaluate(async (url) => {
      const response = await fetch(url);
      return response.json();
    }, hubUrl);

    expect(health).toEqual({ service: 'hub_daemon', status: 'ok' });
  });
}

// Long tab labels (section 4: no fixed-width labels, text must survive 200%; section 13: 30%
// longer strings) wrap instead of being cut, and the navigation item grows with them.
for (const locale of ['de-DE', 'nl-NL', 'fr-FR', 'it-IT', 'es-ES', 'nb-NO', 'nn-NO']) {
  for (const layout of layouts) {
    for (const textSize of ['100%', '200%']) {
      test.describe(`${locale} ${layout.name} navigation at ${textSize} text`, () => {
        test.use({ locale, viewport: { width: layout.width, height: layout.height } });

        test('shows every tab label in full', async ({ page }) => {
          await page.goto('/');
          const navigation = page.getByRole('navigation').first();
          await expect(navigation.getByRole('link')).toHaveCount(4);
          // A browser text size setting reaches the rem-based tokens through the root size.
          await page.addStyleTag({ content: `html { font-size: ${textSize}; }` });

          for (const link of await navigation.getByRole('link').all()) {
            const label = link.locator('[class*="__label"]');
            const name = (await label.textContent()) ?? '';
            const fits = await label.evaluate((element) => {
              const item = element.parentElement!.getBoundingClientRect();
              const box = element.getBoundingClientRect();
              // 2 px of slack: line heights in fractional pixels round up in scrollHeight.
              return (
                element.scrollWidth <= element.clientWidth + 1 &&
                element.scrollHeight <= element.clientHeight + 2 &&
                box.left >= item.left - 1 &&
                box.right <= item.right + 1 &&
                box.top >= item.top - 1 &&
                box.bottom <= item.bottom + 1
              );
            });
            expect(fits, name).toBe(true);
          }

          // The screen title (the tab's name too) wraps instead of running off the screen.
          const title = page.getByRole('heading', { level: 1 });
          const titleFits = await title.evaluate(
            (element) =>
              element.scrollWidth <= element.clientWidth + 1 &&
              element.getBoundingClientRect().right <= window.innerWidth,
          );
          expect(titleFits, 'screen title').toBe(true);
        });
      });
    }
  }
}

test('redirects the old Setup sections of the previous web UI', async ({ page }) => {
  for (const [from, to] of [
    ['/setup/menu', '/settings'],
    ['/setup/ir-lab', '/devices/tools/ir-lab'],
    ['/setup/users', '/settings/users'],
  ]) {
    await page.goto(`/#${from}`);
    await expect(page).toHaveURL(new RegExp(`#${to}$`));
    await expect(page.getByRole('heading', { name: 'Page not found' })).toHaveCount(0);
  }
});

test('rewrites a legacy view address to its canonical form', async ({ page }) => {
  await page.goto('/#activities');
  await expect(page).toHaveURL(/#\/activities$/);
  await expect(page.getByRole('heading', { name: 'Activities' })).toBeVisible();
});
