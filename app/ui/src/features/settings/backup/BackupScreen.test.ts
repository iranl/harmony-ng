import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { bundleFixture } from '../../../test/fixtures/backup';
import { mockHubHttp } from '../../../test/mock-hub-http';
import { HubError } from '../../../lib/services/http';
import BackupScreen from './BackupScreen.svelte';
import { RestoreJob } from './restore-job.svelte';

let saved: { name: string; blob: Blob }[] = [];

beforeEach(() => {
  saved = [];
  // jsdom has no object URLs: the test keeps the file the screen hands to the download.
  URL.createObjectURL = (blob: Blob) => {
    saved.push({ name: '', blob: blob });
    return 'blob:backup';
  };
  URL.revokeObjectURL = () => {};
  vi.spyOn(HTMLAnchorElement.prototype, 'click').mockImplementation(function (
    this: HTMLAnchorElement,
  ) {
    saved[saved.length - 1].name = this.download;
  });
});

afterEach(() => vi.restoreAllMocks());

/** The Hub's exports (docs/API.md 9.1): what a restore of each type reads back. */
const exports: Record<string, () => unknown> = {
  '/export/bundle': bundleFixture,
  '/export/wifi': () => 'network={}\n',
  '/export/devices': () => bundleFixture().devices,
  '/export/mqtt': () => bundleFixture().mqtt,
};

function renderScreen(post: (path: string, body: Record<string, unknown>) => Promise<unknown>) {
  const http = mockHubHttp(async (path: string) => {
    const read = exports[path];
    if (!read) throw new Error(`unexpected GET ${path}`);
    return read();
  }, post);
  render(BackupScreen, { http, job: new RestoreJob() });
  return http;
}

const bundleFile = () =>
  new File([JSON.stringify(bundleFixture())], 'harmony_backup_bundle.json', {
    type: 'application/json',
  });

describe('BackupScreen, download', () => {
  it('downloads each backup under the Hub file name, and offers no Hub id of its own', async () => {
    const http = renderScreen(async () => ({}));
    const downloads = screen.getByRole('list', { name: 'Download' });
    expect(within(downloads).getAllByRole('button')).toHaveLength(9);
    expect(within(downloads).queryByRole('button', { name: /Hub id$/ })).toBeNull();

    await userEvent.click(within(downloads).getByRole('button', { name: /Full backup/ }));
    await userEvent.click(within(downloads).getByRole('button', { name: /Wi-Fi/ }));

    await waitFor(() =>
      expect(saved.map((file) => file.name)).toEqual([
        'harmony_backup_bundle.json',
        'wpa_supplicant.conf',
      ]),
    );
    expect(http.get.mock.calls.map((call) => call[0])).toEqual(['/export/bundle', '/export/wifi']);
    expect(JSON.parse(await saved[0].blob.text())).toEqual(bundleFixture());
    expect(await saved[1].blob.text()).toBe('network={}\n');
  });
});

describe('BackupScreen, restore', () => {
  it('checks the file, restores without the network, then compares what the Hub stored', async () => {
    const http = renderScreen(async () => ({ ok: true, message: 'Restored successfully' }));
    await userEvent.upload(
      screen.getByLabelText('Choose a file', { selector: 'input' }),
      bundleFile(),
    );

    expect(
      await screen.findByText(/Ready to restore: Devices \(2\), Activities \(1\)/),
    ).toBeInTheDocument();
    expect(
      screen.getByRole('switch', { name: 'Restore Wi-Fi and Ethernet too' }),
    ).not.toBeChecked();
    await userEvent.click(screen.getByRole('button', { name: 'Restore' }));

    const dialog = screen.getByRole('alertdialog', { name: 'Restore Full backup?' });
    expect(dialog).toHaveTextContent('Devices (2)');
    expect(dialog).not.toHaveTextContent('Wi-Fi');
    expect(http.post).not.toHaveBeenCalled();
    await userEvent.click(within(dialog).getByRole('button', { name: 'Restore' }));

    expect(
      await screen.findByText('Restored: the Hub stores what the file holds.'),
    ).toBeInTheDocument();
    expect(http.post.mock.calls[0]?.slice(0, 2)).toEqual([
      '/import',
      { target: 'bundle', payload: bundleFixture(), restore_network: false },
    ]);
    expect(http.get.mock.calls.map((call) => call[0])).toEqual(['/export/bundle']);
    expect(screen.getByText('Left as they were: Wi-Fi, Ethernet')).toBeInTheDocument();
  });

  it('restores the network only with the option, after its warning', async () => {
    const http = renderScreen(async () => ({ ok: true }));
    await userEvent.upload(
      screen.getByLabelText('Choose a file', { selector: 'input' }),
      bundleFile(),
    );
    await userEvent.click(
      await screen.findByRole('switch', { name: 'Restore Wi-Fi and Ethernet too' }),
    );
    expect(await screen.findByText(/The Hub may leave the network/)).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Restore' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Restore Full backup?' });
    expect(dialog).toHaveTextContent('Wi-Fi');
    expect(dialog).toHaveTextContent('The Hub may leave the network');
    await userEvent.click(within(dialog).getByRole('button', { name: 'Restore' }));

    await waitFor(() =>
      expect(http.post.mock.calls[0]?.[1]).toMatchObject({ restore_network: true }),
    );
  });

  it('picks the type from the file name and stops a file of another type', async () => {
    renderScreen(async () => ({ ok: true }));
    const type = screen.getByRole('combobox', { name: 'Backup type' });
    await userEvent.upload(
      screen.getByLabelText('Choose a file', { selector: 'input' }),
      new File(['network={}\n'], 'wpa_supplicant.conf'),
    );
    await waitFor(() => expect(type).toHaveValue('wifi'));
    expect(await screen.findByText(/The Hub may leave the network/)).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Clear' }));
    await userEvent.selectOptions(type, 'devices');
    await userEvent.click(screen.getByLabelText('Or paste the file’s text'));
    await userEvent.paste(JSON.stringify(bundleFixture()));

    expect(screen.getByRole('alert')).toHaveTextContent('This is a full backup');
    expect(screen.getByRole('button', { name: 'Restore' })).toBeDisabled();
  });

  it('restores pasted devices on their own, and compares them with the list the Hub stores', async () => {
    const http = renderScreen(async () => ({ ok: true }));
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Backup type' }), 'devices');
    expect(screen.queryByRole('switch', { name: 'Restore Wi-Fi and Ethernet too' })).toBeNull();
    await userEvent.click(screen.getByLabelText('Or paste the file’s text'));
    await userEvent.paste(JSON.stringify(bundleFixture().devices));

    expect(screen.getByRole('status')).toHaveTextContent('Ready to restore: Devices (2).');
    await userEvent.click(screen.getByRole('button', { name: 'Restore' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Restore Devices?' });
    expect(dialog).not.toHaveTextContent('The Hub may leave the network');
    await userEvent.click(within(dialog).getByRole('button', { name: 'Restore' }));

    expect(
      await screen.findByText('Restored: the Hub stores what the file holds.'),
    ).toBeInTheDocument();
    expect(http.post.mock.calls[0]?.slice(0, 2)).toEqual([
      '/import',
      { target: 'devices', payload: bundleFixture().devices, restore_network: false },
    ]);
    expect(http.get.mock.calls.map((call) => call[0])).toEqual(['/export/devices']);
  });

  it('sends pasted Wi-Fi text as it is, after the network warning', async () => {
    const http = renderScreen(async () => ({ ok: true }));
    const wifi = 'network={\n  ssid="placeholder"\n}\n';
    await userEvent.selectOptions(screen.getByRole('combobox', { name: 'Backup type' }), 'wifi');
    await userEvent.click(screen.getByLabelText('Or paste the file’s text'));
    await userEvent.paste(wifi);

    await userEvent.click(screen.getByRole('button', { name: 'Restore' }));
    const dialog = screen.getByRole('alertdialog', { name: 'Restore Wi-Fi?' });
    expect(dialog).toHaveTextContent('The Hub may leave the network');
    await userEvent.click(within(dialog).getByRole('button', { name: 'Restore' }));

    // The Hub stores another text than the one sent: the report says so.
    expect(
      await screen.findByText('Restored, but the Hub stores some parts otherwise than the file.'),
    ).toBeInTheDocument();
    expect(http.post.mock.calls[0]?.[1]).toEqual({
      target: 'wifi',
      payload: wifi,
      restore_network: false,
    });
  });

  it('restores the MQTT settings from their own file', async () => {
    const http = renderScreen(async () => ({ ok: true }));
    await userEvent.upload(
      screen.getByLabelText('Choose a file', { selector: 'input' }),
      new File([JSON.stringify(bundleFixture().mqtt)], 'mqtt.json'),
    );
    await waitFor(() =>
      expect(screen.getByRole('combobox', { name: 'Backup type' })).toHaveValue('mqtt'),
    );

    await userEvent.click(screen.getByRole('button', { name: 'Restore' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Restore' }),
    );

    expect(
      await screen.findByText('Restored: the Hub stores what the file holds.'),
    ).toBeInTheDocument();
    expect(http.post.mock.calls[0]?.[1]).toEqual({
      target: 'mqtt',
      payload: bundleFixture().mqtt,
      restore_network: false,
    });
  });

  it('says nothing was changed when the Hub refuses, with its message under Details', async () => {
    const http = renderScreen(async () => {
      throw new HubError('http', "Import refused, nothing was changed: 'settings' is not valid", {
        status: 400,
      });
    });
    await userEvent.upload(
      screen.getByLabelText('Choose a file', { selector: 'input' }),
      bundleFile(),
    );
    await userEvent.click(await screen.findByRole('button', { name: 'Restore' }));
    await userEvent.click(
      within(screen.getByRole('alertdialog')).getByRole('button', { name: 'Restore' }),
    );

    expect(
      await screen.findByText('The Hub refused the restore: nothing was changed.'),
    ).toBeInTheDocument();
    expect(screen.getByText(/'settings' is not valid/)).toBeInTheDocument();
    expect(http.get).not.toHaveBeenCalled();
  });
});
