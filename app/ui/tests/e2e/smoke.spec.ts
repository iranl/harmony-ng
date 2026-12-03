import { expect, test } from '@playwright/test';

type CspViolation = { directive: string; blockedURI: string };

test('shows the application name', async ({ page }) => {
  await page.goto('/');

  await expect(page.getByRole('heading', { name: 'Harmony-NG' })).toBeVisible();
});

test('loads without a content security policy violation', async ({ page }) => {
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
