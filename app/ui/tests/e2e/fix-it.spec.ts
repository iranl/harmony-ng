import { expect, test } from '@playwright/test';
import type { ActivityHelpList } from '../../src/lib/services/activities.ts';
import { activityHelpFixture, helpTvFixture } from '../../src/test/fixtures/activityHelp.ts';
import { deviceStateOnFixture } from '../../src/test/fixtures/deviceState.ts';
import { activityState, fakeHub } from './fake-hub.ts';

/** The Fix it sheet of the Remote tab (docs/UI_DESIGN.md 7.3) on each window class. */
for (const width of [360, 768, 1024, 1440]) {
  test(`repairs one device of the running activity from Fix it at ${width} px`, async ({
    page,
  }) => {
    await page.setViewportSize({ width, height: 900 });
    const fixes: unknown[] = [];
    let answer: { status?: number; json: object } = {
      status: 409,
      json: { ok: false, error: 'Busy: device 2002 is being powered', busy: 'device_power' },
    };
    const hub = await fakeHub(page, activityState('1001', 2), {
      capabilities: ['activity_help_fix'],
    });
    let list: ActivityHelpList = activityHelpFixture;
    await page.route('**/api/activity/help?*', (route) => route.fulfill({ json: list }));
    await page.route('**/api/activity/help/fix', (route) => {
      fixes.push(route.request().postDataJSON());
      return route.fulfill(answer);
    });
    await page.goto('/#/remote');

    const open = page.getByRole('button', { name: 'Fix it' });
    await open.click();
    const sheet = page.getByRole('dialog', { name: 'Something not right?' });
    await expect(
      sheet.getByRole('button', { name: 'Resend everything that’s needed' }),
    ).toBeFocused();
    const input = sheet.getByRole('button', { name: 'Switch to HDMI 1' });
    await expect(input).toHaveAccessibleDescription('Now on HDMI 2');
    for (const button of await sheet.getByRole('button').all()) {
      const { x, width: across } = (await button.boundingBox())!;
      expect(x).toBeGreaterThanOrEqual(0);
      expect(x + across).toBeLessThanOrEqual(width);
    }

    await input.click();
    await expect(
      sheet.getByText('The Hub is still sending commands. Try again in a moment.'),
    ).toBeVisible();

    answer = { json: { ok: true, state: 'sent' } };
    await input.click();
    await expect(sheet.getByText('Sent to TV.')).toBeVisible();
    expect(fixes.at(-1)).toEqual({ device: '2001', fix: 'input' });

    // The TV reports its new input: the sheet follows, without being opened again.
    list = {
      ...activityHelpFixture,
      devices: [
        { ...helpTvFixture, input: { ...helpTvFixture.input, observed: 'HDMI 1', needed: false } },
      ],
    };
    hub.send({ type: 'device_state', devices: [deviceStateOnFixture] });
    await expect(input).toHaveAccessibleDescription('Already selected');

    await page.keyboard.press('Escape');
    await expect(sheet).toHaveCount(0);
    await expect(open).toBeFocused();
  });
}

test('has no Fix it on a Hub without the single fixes', async ({ page }) => {
  await fakeHub(page, activityState('1001', 2));
  await page.goto('/#/remote');
  await expect(page.getByRole('button', { name: 'Edit on-screen buttons' })).toBeVisible();
  await expect(page.getByRole('button', { name: 'Fix it' })).toHaveCount(0);
});
