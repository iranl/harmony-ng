import { render, screen, waitFor, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import AppShell from './AppShell.svelte';

// The device page is a one-field form that guards its unsaved changes.
vi.mock('../devices/DeviceScreen.svelte', () => import('../../test/harness/FormScreen.svelte'));

/** A fixed viewport: the layouts only read the min-width queries of window-size.svelte.ts. */
function setWidth(width: number): void {
  Object.defineProperty(window, 'matchMedia', {
    configurable: true,
    value: (query: string) => ({
      matches: width >= Number(/\d+/.exec(query)?.[0] ?? 0),
      addEventListener: () => {},
      removeEventListener: () => {},
    }),
  });
}

/** Opens Devices, then the form through a link, so the in-app Back has a page to return to. */
async function openForm(): Promise<HTMLInputElement> {
  render(AppShell, {
    hub: {
      connection: 'connected',
      configChanged: null,
      connectingVisible: false,
      resyncCount: 0,
      rfStatus: null,
      snapshot: null,
      activityState: null,
      activityProgress: null,
      sleepTimer: null,
      sleepTimerAt: 0,
      staleFiles: [],
      markFresh: vi.fn(),
      updateState: null,
      start: vi.fn(),
      dispose: vi.fn(),
      retry: vi.fn(),
      requireSignIn: vi.fn(),
    },
    session: { status: 'open', role: 'admin', signIn: vi.fn(), refresh: vi.fn() },
  });
  await screen.findByRole('heading', { name: 'Devices' });
  window.location.hash = '#/devices/tv-1';
  await screen.findByRole('heading', { name: 'Form' });
  const field = screen.getByRole<HTMLInputElement>('textbox', { name: 'Name' });
  await userEvent.type(field, 'Living room');
  return field;
}

/** The dialog is up, its safe choice has the focus, and the address still names the form. */
async function expectAsked(): Promise<void> {
  const dialog = await screen.findByRole('alertdialog', { name: 'Discard changes?' });
  expect(dialog).toHaveTextContent('The changes on this page are not saved yet.');
  await waitFor(() => expect(screen.getByRole('button', { name: 'Keep editing' })).toHaveFocus());
  await waitFor(() => expect(window.location.hash).toBe('#/devices/tv-1'));
}

async function keepEditing(field: HTMLInputElement): Promise<void> {
  await userEvent.click(screen.getByRole('button', { name: 'Keep editing' }));
  expect(screen.queryByRole('alertdialog')).toBeNull();
  expect(screen.getByRole('heading', { name: 'Form' })).toBeInTheDocument();
  expect(field).toHaveValue('Living room');
  expect(window.location.hash).toBe('#/devices/tv-1');
}

async function discard(heading: string, hash: string): Promise<void> {
  await userEvent.click(screen.getByRole('button', { name: 'Discard' }));
  const title = await screen.findByRole('heading', { name: heading });
  await waitFor(() => expect(title).toHaveFocus());
  expect(window.location.hash).toBe(hash);
}

beforeEach(() => {
  window.history.replaceState(null, '', '#/devices');
  setWidth(360);
  vi.spyOn(window, 'scrollTo').mockImplementation(() => {});
});

afterEach(() => {
  vi.restoreAllMocks();
});

describe('AppShell unsaved changes', () => {
  it('leaves an untouched form without asking', async () => {
    await openForm();
    await userEvent.clear(screen.getByRole('textbox', { name: 'Name' }));

    await userEvent.click(screen.getByRole('button', { name: 'Back' }));

    expect(await screen.findByRole('heading', { name: 'Devices' })).toBeInTheDocument();
    expect(screen.queryByRole('alertdialog')).toBeNull();
  });

  it('asks before the top bar Back leaves the form', async () => {
    const field = await openForm();

    await userEvent.click(screen.getByRole('button', { name: 'Back' }));
    await expectAsked();
    await keepEditing(field);

    await userEvent.click(screen.getByRole('button', { name: 'Back' }));
    await expectAsked();
    await discard('Devices', '#/devices');
  });

  it.each([
    ['bottom bar', 700],
    ['navigation rail', 1024],
  ])('asks before a tab of the %s leaves the form', async (_name, width) => {
    setWidth(width);
    const field = await openForm();
    const navigation = screen.getByRole('navigation', { name: 'Primary' });
    const settings = within(navigation).getByRole('link', { name: 'Settings' });

    await userEvent.click(settings);
    await expectAsked();
    await keepEditing(field);

    await userEvent.click(settings);
    await expectAsked();
    await discard('Settings', '#/settings');
  });

  it('asks before the browser Back leaves the form, keeping the address right', async () => {
    const field = await openForm();

    window.history.back();
    await expectAsked();
    await keepEditing(field);

    window.history.back();
    await expectAsked();
    await discard('Devices', '#/devices');
  });

  it('takes the guard away with the form', async () => {
    await openForm();
    await userEvent.click(screen.getByRole('button', { name: 'Back' }));
    await discard('Devices', '#/devices');

    window.location.hash = '#/settings';

    expect(await screen.findByRole('heading', { name: 'Settings' })).toBeInTheDocument();
    expect(screen.queryByRole('alertdialog')).toBeNull();
  });
});
