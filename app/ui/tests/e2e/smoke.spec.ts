import { expect, test, type Page } from '@playwright/test';

type CspViolation = { directive: string; blockedURI: string };

const layouts = [
  { name: 'compact', width: 360, height: 800 },
  { name: 'expanded', width: 1024, height: 800 },
] as const;

/**
 * Records CSP violations and console errors from the first navigation on. `vite preview` has no
 * Hub, so the browser's own error for the failed `/ws` handshake is expected and left out.
 */
async function watchPageErrors(page: Page): Promise<() => Promise<void>> {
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
      await expect(page.getByRole('heading', { name: 'Device' })).toBeVisible();
      await expect(page.getByRole('button', { name: 'Back' })).toBeVisible();
      if (layout.name === 'compact') {
        await expect(page.locator('.bottom-bar')).toHaveCount(0);
      }

      await page.reload();
      await expect(page.getByRole('heading', { name: 'Device' })).toBeVisible();

      await page.getByRole('button', { name: 'Back' }).click();
      await expect(page).toHaveURL(/#\/devices$/);
      await expect(page.getByRole('heading', { name: 'Devices' })).toBeVisible();

      await expectNoPageErrors();
    });
  });
}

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

// Long tab labels (section 4: no fixed-width labels; section 13: 30% longer strings) wrap
// instead of being cut with an ellipsis.
for (const { locale, labels } of [
  { locale: 'de-DE', labels: ['Fernbedienung', 'Einstellungen'] },
  { locale: 'nl-NL', labels: ['Afstandsbediening', 'Activiteiten', 'Instellingen'] },
]) {
  for (const layout of layouts) {
    test.describe(`${locale} ${layout.name} navigation`, () => {
      test.use({ locale, viewport: { width: layout.width, height: layout.height } });

      test('shows every tab label in full', async ({ page }) => {
        await page.goto('/');
        const navigation = page.getByRole('navigation').first();
        for (const label of labels) {
          const text = navigation.getByText(label, { exact: true });
          await expect(text).toBeVisible();
          const clipped = await text.evaluate(
            (element) =>
              element.scrollWidth > element.clientWidth + 1 ||
              element.scrollHeight > element.clientHeight + 1,
          );
          expect(clipped, label).toBe(false);
        }
      });
    });
  }
}

test('redirects the old Setup sections of the previous web UI', async ({ page }) => {
  for (const [from, to] of [
    ['/setup/menu', '/settings'],
    ['/setup/ir-lab', '/devices'],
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
