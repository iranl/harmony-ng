import { expect, type Locator, type Page } from '@playwright/test';

/**
 * The snackbar showing `text` ends above the bar stuck to the bottom of the page, with its 16 px
 * gap (less half a pixel of rounding): at the end of the page the bar rests the content's bottom
 * padding higher, and the clearance must follow it. It follows a bar that changes height in the
 * next frame, before the paint, so the measure is retried until then.
 */
export async function expectSnackbarAbove(
  page: Page,
  text: string,
  bar: Locator = page.locator('.save-bar'),
): Promise<void> {
  const snackbar = page.getByRole('group').filter({ hasText: text });
  await expect(snackbar).toBeVisible();
  const gap = async () => {
    const message = (await snackbar.boundingBox())!;
    const { y: top } = (await bar.boundingBox())!;
    return top - (message.y + message.height);
  };
  await expect.poll(gap).toBeGreaterThanOrEqual(15.5);
}

/** Scrolls the page to its end at once (a wheel event would not wait for the scroll). */
export async function scrollToEnd(page: Page): Promise<void> {
  await page.evaluate(() => window.scrollTo(0, document.documentElement.scrollHeight));
}
