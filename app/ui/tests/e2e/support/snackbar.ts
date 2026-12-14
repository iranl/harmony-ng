import { expect, type Locator, type Page } from '@playwright/test';

/** The snackbar showing `text` ends above the bar stuck to the bottom of the page. */
export async function expectSnackbarAbove(
  page: Page,
  text: string,
  bar: Locator = page.locator('.save-bar'),
): Promise<void> {
  const snackbar = page.getByRole('group').filter({ hasText: text });
  await expect(snackbar).toBeVisible();
  const message = (await snackbar.boundingBox())!;
  const { y: top } = (await bar.boundingBox())!;
  expect(message.y + message.height).toBeLessThanOrEqual(top);
}
