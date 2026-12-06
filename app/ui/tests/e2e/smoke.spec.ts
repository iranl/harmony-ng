import { expect, test } from '@playwright/test';

type CspViolation = { directive: string; blockedURI: string };

test('shows the application name without a content security policy violation', async ({ page }) => {
  const consoleErrors: string[] = [];
  page.on('console', (message) => {
    if (message.type() === 'error') consoleErrors.push(message.text());
  });

  await page.addInitScript(() => {
    const violations: { directive: string; blockedURI: string }[] = [];
    Object.assign(window, { cspViolations: violations });
    window.addEventListener('securitypolicyviolation', (event) => {
      violations.push({ directive: event.effectiveDirective, blockedURI: event.blockedURI });
    });
  });

  await page.goto('/');
  await expect(page.getByRole('heading', { name: 'Harmony-NG' })).toBeVisible();

  const violations = await page.evaluate(
    () => (window as unknown as { cspViolations: CspViolation[] }).cspViolations,
  );

  expect(violations).toEqual([]);
  expect(consoleErrors).toEqual([]);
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
