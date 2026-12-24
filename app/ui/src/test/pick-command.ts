import { screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';

/** Opens a command field of `scope` and picks a command, after its device's chip when one is given. */
export async function pickCommand(
  scope: HTMLElement,
  command: string,
  { device, field = 'Command' }: { device?: string; field?: string } = {},
): Promise<void> {
  await userEvent.click(within(scope).getByLabelText(field));
  const picker = within(screen.getByRole('dialog', { name: 'Choose a command' }));
  if (device) await userEvent.click(picker.getByRole('button', { name: device }));
  await userEvent.click(picker.getByRole('option', { name: command }));
}
