import { expect, test, type Page } from '@playwright/test';
import { hubSettingsFixture } from '../../src/test/fixtures/settings.ts';
import { a11yHub } from './support/a11y-hub.ts';
import { pickCommand } from './support/pick-command.ts';

/**
 * A slow Hub (the parity audit ran the suite with 100 ms of round trip, docs/PARITY_REPORT.md):
 * the answer to a save of `path` waits until the test lets it go, so what the page does while
 * the save runs is checked, not raced.
 */
async function holdSave(
  page: Page,
  path: string,
  answer: (body: unknown) => { status?: number; json: unknown },
): Promise<() => void> {
  let release = () => {};
  const held = new Promise<void>((done) => (release = done));
  await page.route(`**${path}`, async (route) => {
    if (route.request().method() !== 'POST') return route.fallback();
    await held;
    return route.fulfill(answer(route.request().postDataJSON()));
  });
  return release;
}

const discard = (page: Page) => page.getByRole('alertdialog', { name: 'Discard changes?' });
const tab = (page: Page, name: string) =>
  page.getByRole('navigation', { name: 'Primary' }).getByRole('link', { name });

test.beforeEach(async ({ page }) => {
  await a11yHub(page);
});

test('a settings page left during its save waits for it, then goes without asking', async ({
  page,
}) => {
  const release = await holdSave(page, '/api/settings', (body) => ({
    json: { ...hubSettingsFixture, ...(body as object) },
  }));
  await page.goto('/#/settings/hub');
  await page.getByRole('textbox', { name: 'Hub name' }).fill('Living room');
  await page.getByRole('button', { name: 'Save' }).click();

  await tab(page, 'Remote').click();
  await expect(page).toHaveURL(/#\/settings\/hub$/);
  await expect(discard(page)).toHaveCount(0);

  release();
  await expect(page).toHaveURL(/#\/remote$/);
  await expect(page.getByText('Hub settings saved')).toBeVisible();
  await expect(discard(page)).toHaveCount(0);
});

test('device settings left during a save that fails stay, and ask', async ({ page }) => {
  const release = await holdSave(page, '/api/device-save', () => ({
    status: 500,
    json: { ok: false, error: 'Storage full' },
  }));
  await page.goto('/#/devices/2001/settings');
  await page.getByRole('textbox', { name: 'Name' }).fill('Living TV');
  await page.getByRole('button', { name: 'Save' }).click();
  await page.getByRole('button', { name: 'Back', exact: true }).click();
  await expect(discard(page)).toHaveCount(0);

  release();
  await expect(discard(page)).toBeVisible();
  await discard(page).getByRole('button', { name: 'Keep editing' }).click();
  await expect(page).toHaveURL(/#\/devices\/2001\/settings$/);
  await expect(page.getByRole('textbox', { name: 'Name' })).toHaveValue('Living TV');
});

test('the steppers look off while the page saves', async ({ page }) => {
  const release = await holdSave(page, '/api/device-save', () => ({ json: { ok: true } }));
  await page.goto('/#/devices/2001/settings');
  const more = page.getByRole('button', { name: 'More: Warm-up time (ms)' });
  await page.getByRole('textbox', { name: 'Name' }).fill('Living TV');
  await more.hover();
  const hovered = await more.evaluate((button) => getComputedStyle(button).backgroundColor);
  await expect(more).toHaveCSS('opacity', '1');

  await page.getByRole('button', { name: 'Save' }).click();
  await expect(more).toBeDisabled();
  await more.hover({ force: true });
  await expect(more).toHaveCSS('opacity', '0.38');
  await expect(more).not.toHaveCSS('background-color', hovered);

  // Forced colours draw the signs themselves: grey, as the browser's own disabled text.
  await page.emulateMedia({ forcedColors: 'active' });
  const [sign, grey] = await more.evaluate((button) => {
    const probe = document.body.appendChild(document.createElement('i'));
    probe.style.cssText = 'forced-color-adjust: none; color: GrayText';
    const colors = [
      getComputedStyle(button.firstElementChild!, '::before').backgroundColor,
      getComputedStyle(probe).color,
    ];
    probe.remove();
    return colors;
  });
  expect(sign).toBe(grey);
  release();
});

test('the on-screen buttons editor keeps Done off while it saves, and an edit made meanwhile asks', async ({
  page,
}) => {
  const release = await holdSave(page, '/api/ui-remote-layout', () => ({ json: { ok: true } }));
  await page.goto('/#/remote');
  await page.getByRole('button', { name: 'Edit on-screen buttons' }).click();
  const editor = page.getByRole('region', { name: 'On-screen buttons' });
  const addButton = async (command: string) => {
    await editor.getByRole('button', { name: 'Add a button' }).click();
    const sheet = page.getByRole('dialog', { name: 'New button' });
    await pickCommand(sheet, command);
    await sheet.getByRole('button', { name: 'Save' }).click();
  };
  await addButton('PowerOff');
  await editor.getByRole('button', { name: 'Save to the Hub' }).click();
  await expect(editor.getByRole('button', { name: 'Done' })).toBeDisabled();

  // Not in the request: still unsaved once the Hub answers.
  await addButton('Input HDMI 1');
  await tab(page, 'Devices').click();
  await expect(discard(page)).toHaveCount(0);
  release();
  await expect(discard(page)).toBeVisible();
  await expect(page).toHaveURL(/#\/remote$/);
});
