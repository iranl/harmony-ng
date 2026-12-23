import type { Locator } from '@playwright/test';

/** Opens the Command field of an editor and picks a command, after its device's chip if given. */
export async function pickCommand(
  editor: Locator,
  command: string,
  device?: string,
): Promise<void> {
  await editor.getByRole('button', { name: /^Command / }).click();
  const picker = editor.getByRole('dialog', { name: 'Choose a command' });
  if (device) await picker.getByRole('button', { name: device, exact: true }).click();
  await picker.getByRole('option', { name: command, exact: true }).click();
}
