import { render, screen } from '@testing-library/svelte';
import { setLocale } from '@ui/lib/i18n/index.svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import type { PromptEvent } from '../lib/backend';
import PromptSheet from './PromptSheet.svelte';

function show(prompt: Omit<PromptEvent, 'type'>) {
  const onreply = vi.fn();
  const view = render(PromptSheet, {
    prompt: { type: 'prompt', ...prompt },
    title: 'Wi-Fi',
    onreply,
  });
  return { onreply, view };
}

describe('PromptSheet', () => {
  afterEach(async () => {
    await setLocale('en');
    localStorage.clear();
  });

  it('shows the question and its choices in the window’s language, by their keys', async () => {
    await setLocale('fr');
    show({
      id: 'method',
      kind: 'choice',
      label: 'How is the Hub connected?',
      key: 'prompt.method',
      choices: [
        { value: 'usb', label: 'USB cable (Harmony Hub)', key: 'prompt.method_usb' },
        { value: 'lan', label: 'Network only', key: 'prompt.method_lan' },
      ],
    });
    expect(
      screen.getByRole('radiogroup', { name: 'Comment le Hub est-il connecté ?' }),
    ).toBeInTheDocument();
    expect(screen.getByRole('radio', { name: 'Câble USB (Harmony Hub)' })).toBeInTheDocument();
    expect(screen.getByRole('radio', { name: /^Réseau seulement/ })).toBeInTheDocument();
  });

  it('fills a choice with what it names: a Hub found on the network', async () => {
    await setLocale('de');
    show({
      id: 'method',
      kind: 'choice',
      label: 'How is the Hub connected?',
      key: 'prompt.method',
      default: 'hub:192.0.2.10',
      choices: [
        {
          value: 'hub:192.0.2.10',
          label: 'Update Den at 192.0.2.10 over the network (Harmony-NG)',
          key: 'prompt.method_update',
          params: { name: 'Den', address: '192.0.2.10' },
        },
        { value: 'usb', label: 'USB cable (Harmony Hub)', key: 'prompt.method_usb' },
      ],
    });
    expect(
      screen.getByRole('radio', {
        name: 'Den unter 192.0.2.10 über das Netzwerk aktualisieren (Harmony-NG)',
      }),
    ).toBeChecked();
  });

  it('fills a question with what it names, and keeps a tool’s unknown question as the tool asks it', async () => {
    await setLocale('de');
    const { view } = show({
      id: 'wifi_password',
      kind: 'secret',
      label: "Wi-Fi password for 'Home'",
      key: 'prompt.wifi_password',
      params: { ssid: 'Home' },
    });
    expect(screen.getByLabelText('WLAN-Passwort für „Home“')).toHaveAttribute('type', 'password');
    await view.rerender({
      prompt: { type: 'prompt', id: 'tool_confirm', kind: 'confirm', label: 'Go on? [y/N]' },
    });
    expect(screen.getByText('Go on? [y/N]')).toBeInTheDocument();
  });

  it('asks for text, starting from the default', async () => {
    const { onreply } = show({
      id: 'wifi_ssid',
      kind: 'text',
      label: 'Network name',
      default: 'Home',
    });
    expect(screen.getByRole('dialog', { name: 'Wi-Fi' })).toBeInTheDocument();
    const field = screen.getByLabelText('Network name');
    expect(field).toHaveValue('Home');
    await userEvent.type(field, '-5G');
    await userEvent.click(screen.getByRole('button', { name: 'Continue' }));
    expect(onreply).toHaveBeenCalledWith({ id: 'wifi_ssid', value: 'Home-5G' });
  });

  it('asks for a secret in a password field it empties once sent', async () => {
    const { onreply } = show({ id: 'wifi_password', kind: 'secret', label: 'Password' });
    const field = screen.getByLabelText('Password');
    expect(field).toHaveAttribute('type', 'password');
    expect(screen.getByRole('button', { name: 'Show password' })).toBeInTheDocument();
    await userEvent.type(field, 'hunter2{Enter}');
    expect(onreply).toHaveBeenCalledWith({ id: 'wifi_password', value: 'hunter2' });
    expect(field).toHaveValue('');
  });

  it('asks for a choice and needs one', async () => {
    const { onreply } = show({
      id: 'link',
      kind: 'choice',
      label: 'How is the Hub connected?',
      choices: [
        { value: 'usb', label: 'USB cable' },
        { value: 'lan', label: 'Network (LAN)' },
      ],
    });
    expect(
      screen.getByRole('radiogroup', { name: 'How is the Hub connected?' }),
    ).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Continue' }));
    expect(onreply).not.toHaveBeenCalled();
    expect(screen.getByRole('alert')).toHaveTextContent('Choose an option.');
    await userEvent.click(screen.getByRole('radio', { name: 'Network (LAN)' }));
    await userEvent.click(screen.getByRole('button', { name: 'Continue' }));
    expect(onreply).toHaveBeenCalledWith({ id: 'link', value: 'lan' });
  });

  it('selects the default choice', async () => {
    show({
      id: 'link',
      kind: 'choice',
      label: 'Link',
      choices: [
        { value: 'usb', label: 'USB cable' },
        { value: 'lan', label: 'Network (LAN)' },
      ],
      default: 'usb',
    });
    await tick();
    expect(screen.getByRole('radio', { name: 'USB cable' })).toBeChecked();
  });

  it('asks to confirm with Yes and No', async () => {
    const { onreply } = show({ id: 'deploy', kind: 'confirm', label: 'Install now?' });
    expect(screen.getByText('Install now?')).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'No' }));
    expect(onreply).toHaveBeenLastCalledWith({ id: 'deploy', value: false });
    await userEvent.click(screen.getByRole('button', { name: 'Yes' }));
    expect(onreply).toHaveBeenLastCalledWith({ id: 'deploy', value: true });
  });

  it("offers a confirm's default first, so Enter gives the installer's own answer", async () => {
    const { onreply, view } = show({
      id: 'icons',
      kind: 'confirm',
      label: 'Icons?',
      default: true,
    });
    expect(screen.getByRole('button', { name: 'Yes' })).toHaveFocus();
    await userEvent.keyboard('{Enter}');
    expect(onreply).toHaveBeenLastCalledWith({ id: 'icons', value: true });
    // The next confirm moves the focus to its own default; with none, No comes first.
    await view.rerender({
      prompt: { type: 'prompt', id: 'battery', kind: 'confirm', label: 'Battery?', default: false },
    });
    expect(screen.getByRole('button', { name: 'No' })).toHaveFocus();
    await view.rerender({
      prompt: {
        type: 'prompt',
        id: 'tool_confirm',
        kind: 'confirm',
        label: 'Keep?',
        default: true,
      },
    });
    expect(screen.getByRole('button', { name: 'Yes' })).toHaveFocus();
    await view.rerender({
      prompt: { type: 'prompt', id: 'wifi_setup', kind: 'confirm', label: 'Wi-Fi?' },
    });
    expect(screen.getByRole('button', { name: 'No' })).toHaveFocus();
    await userEvent.keyboard('{Enter}');
    expect(onreply).toHaveBeenLastCalledWith({ id: 'wifi_setup', value: false });
  });

  it('cancels the prompt when the sheet is closed or Escape is pressed', async () => {
    const { onreply } = show({ id: 'wifi_ssid', kind: 'text', label: 'Network name' });
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(onreply).toHaveBeenLastCalledWith({ id: 'wifi_ssid', cancel: true });
    onreply.mockClear();
    await userEvent.keyboard('{Escape}');
    expect(onreply).toHaveBeenCalledWith({ id: 'wifi_ssid', cancel: true });
  });

  it('starts the next prompt from its own default', async () => {
    const { view } = show({
      id: 'wifi_ssid',
      kind: 'text',
      label: 'Network name',
      default: 'Home',
    });
    await userEvent.type(screen.getByLabelText('Network name'), 'X');
    await view.rerender({
      prompt: {
        type: 'prompt',
        id: 'hub_name',
        kind: 'text',
        label: 'Hub name',
        default: 'Living room',
      },
    });
    expect(screen.getByLabelText('Hub name')).toHaveValue('Living room');
  });
});
