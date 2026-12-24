import { cleanup, render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { HubHttpClient } from '../../lib/services/http';
import { InventoryStore, type InventoryHttp } from '../../lib/services/inventory.svelte';
import type { RfStatusEvent } from '../../lib/services/types';
import { activitiesFixture } from '../../test/fixtures/activities';
import { inventoryFixture } from '../../test/fixtures/inventory';
import { rfStatusFixture } from '../../test/fixtures/rfStatus';
import {
  activityHarness,
  activityState,
  completedFrame,
  stepFrame,
} from '../../test/harness/activity-hub.svelte';
import RemoteScreen from './RemoteScreen.svelte';

const stops: (() => void)[] = [];

function setup({
  state = activityState('-1', 0),
  connected = true,
  admin = true,
  noHub = false,
  activities = activitiesFixture.activities,
  rfStatus = null,
  devices = inventoryFixture.devices,
}: {
  state?: ReturnType<typeof activityState>;
  connected?: boolean;
  admin?: boolean;
  noHub?: boolean;
  activities?: typeof activitiesFixture.activities;
  rfStatus?: RfStatusEvent | null;
  /** The devices the inventory read answers with, or a promise to hold that answer back. */
  devices?: typeof inventoryFixture.devices | Promise<typeof inventoryFixture.devices>;
} = {}) {
  const harness = activityHarness({ state, connected });
  stops.push(harness.stop);
  harness.http.get.mockImplementation(async (path: string) =>
    structuredClone(
      path === '/api/inventory' ? { devices: await devices } : { ...activitiesFixture, activities },
    ),
  );
  const inventory = new InventoryStore(harness.http as unknown as InventoryHttp, harness.hub);
  render(RemoteScreen, {
    control: harness.control,
    hub: Object.assign(harness.hub, { rfStatus }),
    inventory,
    session: { role: admin ? 'admin' : 'user' },
    noHub,
    http: harness.http as unknown as HubHttpClient,
  });
  return { ...harness, user: userEvent.setup() };
}

describe('RemoteScreen', () => {
  beforeEach(async () => {
    await setLocale('en');
  });

  afterEach(() => {
    vi.unstubAllGlobals();
    for (const stop of stops.splice(0)) stop();
  });

  it('offers to add a Hub when the app has none, and reads nothing', () => {
    const { http } = setup({ noHub: true });
    expect(http.get).not.toHaveBeenCalledWith('/api/inventory');

    expect(screen.getByText('No Hub yet: add the Hub this app controls.')).toBeInTheDocument();
    expect(screen.getByRole('link', { name: 'Manage Hubs' })).toHaveAttribute(
      'href',
      '#/settings/hubs',
    );
  });

  it('says the Hub does not answer before it ever did', () => {
    const { http } = setup({ connected: false });

    expect(screen.getByRole('heading', { name: 'Remote' })).toBeInTheDocument();
    expect(
      screen.getByText('The Hub does not answer: its activities show once it is back.'),
    ).toBeInTheDocument();
    expect(http.get).not.toHaveBeenCalledWith('/api/activities');
  });

  it('offers Retry when the Hub answers but its activities cannot be read', async () => {
    const { http, push, user } = setup({ connected: false });
    const answer = http.get.getMockImplementation()!;
    http.get.mockImplementation(async (path: string) => {
      if (path === '/api/activities') throw new Error('Internal error');
      return answer(path);
    });
    push({ connection: 'connected' });

    expect(
      await screen.findByText('Could not read the activities: Internal error'),
    ).toBeInTheDocument();
    http.get.mockImplementation(answer);
    await user.click(screen.getByRole('button', { name: 'Retry' }));
    expect(await screen.findByRole('heading', { name: 'Everything’s off' })).toBeInTheDocument();
  });

  it('lists the activities to start when everything is off, then the devices', async () => {
    const { http, user } = setup();

    expect(await screen.findByRole('heading', { name: 'Everything’s off' })).toBeInTheDocument();
    expect(screen.getByText('What do you want to do?')).toBeInTheDocument();
    const card = await screen.findByRole('button', { name: /Watch TV/ });

    expect(await screen.findByRole('link', { name: /^TV\b/ })).toHaveAttribute(
      'href',
      '#/devices/2001',
    );
    // The tile is the activity's name alone.
    expect(card).toHaveTextContent(/^Watch TV$/);
    await user.click(card);
    expect(http.post).toHaveBeenCalledWith('/api/activity-start', { activity: '1001' });
  });

  it('links the remotes’ page for an admin, on the activity running or on Off', async () => {
    const rfStatus = rfStatusFixture as RfStatusEvent;
    setup({ rfStatus });
    expect(await screen.findByRole('link', { name: 'Edit remotes' })).toHaveAttribute(
      'href',
      '#/settings/remotes/1/buttons',
    );
    cleanup();

    setup({ rfStatus, state: activityState('1001', 2) });
    expect(await screen.findByRole('link', { name: 'Edit remotes' })).toHaveAttribute(
      'href',
      '#/settings/remotes/1/buttons/1001',
    );
  });

  it('has Edit remotes beside the title under the activity bar, after the devices on a phone', async () => {
    const rfStatus = rfStatusFixture as RfStatusEvent;
    setup({ rfStatus });
    const text = await screen.findByRole('link', { name: 'Edit remotes' });
    expect(text).toHaveTextContent('Edit remotes');
    expect(screen.getByRole('banner')).not.toContainElement(text);
    cleanup();

    vi.stubGlobal('matchMedia', () => Object.assign(new EventTarget(), { matches: true }));
    setup({ rfStatus });
    const icon = await screen.findByRole('link', { name: 'Edit remotes' });
    expect(icon).toHaveAttribute('title', 'Edit remotes');
    expect(icon).toHaveAttribute('href', '#/settings/remotes/1/buttons');
    expect(screen.getByRole('banner')).toContainElement(icon);
    cleanup();

    setup({ rfStatus, admin: false });
    await screen.findByRole('button', { name: /Watch TV/ });
    expect(screen.queryByRole('link', { name: 'Edit remotes' })).toBeNull();
  });

  it.each([
    ['a user', { admin: false, rfStatus: rfStatusFixture as RfStatusEvent }],
    ['no paired remote', { rfStatus: { ...rfStatusFixture, slots: [] } as RfStatusEvent }],
  ])('has no Edit remotes with %s', async (_, options) => {
    setup(options);
    await screen.findByRole('button', { name: /Watch TV/ });
    expect(screen.queryByRole('link', { name: 'Edit remotes' })).toBeNull();
    cleanup();

    setup({ ...options, state: activityState('1001', 2) });
    await screen.findByRole('link', { name: 'TV' });
    expect(screen.queryByRole('link', { name: 'Edit remotes' })).toBeNull();
  });

  it('reads the devices again when they change on the Hub', async () => {
    const { http, push } = setup();
    const inventoryReads = () =>
      http.get.mock.calls.filter(([path]) => path === '/api/inventory').length;
    await vi.waitFor(() => expect(inventoryReads()).toBe(1));

    // The Hub store counts each `config_changed` per file it names.
    push({ configRevisions: { settings: 1 } });
    push({ configRevisions: { settings: 1, devices: 1 } });
    await vi.waitFor(() => expect(inventoryReads()).toBe(2));
  });

  it('keeps the activities visible but disabled while the state is unknown', async () => {
    const { push } = setup();
    await screen.findByRole('button', { name: /Watch TV/ });
    push({ connection: 'unreachable' });

    expect(screen.getByRole('heading', { name: 'State unknown' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: /Watch TV/ })).toBeDisabled();
    // A device's page still opens: the list has its own name, and an icon in each row.
    const devices = within(screen.getByRole('list', { name: 'Devices' }));
    const link = devices.getByRole('link', { name: /^TV\b/ });
    expect(link).toHaveAttribute('href', '#/devices/2001');
    expect(link.querySelector('svg')).not.toBeNull();
    expect(screen.getByRole('heading', { name: 'Devices' })).toBeVisible();
  });

  it('offers admins to create the first activity', async () => {
    setup({ activities: [] });

    expect(await screen.findByText('No activities yet.')).toBeInTheDocument();
    expect(screen.getByRole('link', { name: 'Create an activity' })).toHaveAttribute(
      'href',
      '#/activities',
    );
  });

  it('has no Create for the user role', async () => {
    setup({ activities: [], admin: false });

    expect(await screen.findByText('No activities yet.')).toBeInTheDocument();
    expect(screen.queryByRole('link', { name: 'Create an activity' })).toBeNull();
    expect(screen.getByRole('link', { name: /^TV\b/ })).toHaveAttribute('href', '#/devices/2001');
    expect(screen.queryByRole('link', { name: 'Projector' })).toBeNull();
  });

  it('offers admins a first device before an activity on an empty Hub', async () => {
    setup({ activities: [], devices: [] });

    expect(await screen.findByText('This Hub has no devices yet.')).toBeInTheDocument();
    expect(screen.getByRole('link', { name: 'Add your first device' })).toHaveAttribute(
      'href',
      '#/devices',
    );
    expect(screen.queryByText('No activities yet.')).toBeNull();
  });

  it('waits for the devices before it says which step an empty Hub needs first', async () => {
    let devicesRead!: () => void;
    setup({
      activities: [],
      devices: new Promise((resolve) => (devicesRead = () => resolve([]))),
    });

    expect(await screen.findByRole('heading', { name: 'Everything’s off' })).toBeInTheDocument();
    expect(screen.queryByText('No activities yet.')).toBeNull();
    devicesRead();
    expect(await screen.findByText('This Hub has no devices yet.')).toBeInTheDocument();
  });

  it('has no Add for the user role on an empty Hub', async () => {
    setup({ activities: [], devices: [], admin: false });

    expect(await screen.findByText('This Hub has no devices yet.')).toBeInTheDocument();
    expect(screen.queryByRole('link')).toBeNull();
  });

  it('shows the steps of a start as the Hub sends them', async () => {
    const { push } = setup();
    await screen.findByRole('button', { name: /Watch TV/ });
    push({ activityState: activityState('-1', 1) });

    expect(screen.getByRole('heading', { name: 'Switching activity…' })).toBeInTheDocument();
    expect(screen.getByText('Waiting for the Hub…')).toBeInTheDocument();

    push({ activityProgress: stepFrame('1001', 1, 2, 'TV PowerOn') });
    push({ activityProgress: stepFrame('1001', 2, 2, 'Amp InputHdmi1', -6) });
    expect(screen.getByRole('heading', { name: 'Starting Watch TV…' })).toBeInTheDocument();
    expect(screen.getByText('Step 2 of 2')).toBeInTheDocument();
    const steps = screen.getAllByRole('listitem');
    expect(steps[0]).toHaveTextContent('TV PowerOn Sent');
    expect(steps[1]).toHaveTextContent('Amp InputHdmi1 Unknown command');
  });

  it('cancels a start and shows the request queued behind it', async () => {
    const { http, push, user } = setup();
    await screen.findByRole('button', { name: /Watch TV/ });
    push({ activityState: activityState('-1', 1, '1002') });
    push({ activityProgress: stepFrame('1001', 1, 2, 'TV PowerOn') });

    expect(screen.getByText('Next: Listen to Music')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(http.post).toHaveBeenCalledWith('/api/activity-cancel', {});
  });

  it('shows the steps a start could not send over the running activity', async () => {
    const { push } = setup();
    await screen.findByRole('button', { name: /Watch TV/ });
    push({ activityState: activityState('-1', 1) });
    push({ activityProgress: stepFrame('1001', 1, 1, 'TV PowerOn', -5) });
    push({ activityState: activityState('1001', 2), activityProgress: null });
    push({ activityProgress: completedFrame('1001', 1) });

    expect(screen.getByRole('heading', { name: 'Watch TV' })).toBeInTheDocument();
    expect(screen.getByRole('alert')).toHaveTextContent('1 step of Watch TV was not sent.');
    expect(screen.getByText('TV PowerOn · Unknown device')).toBeInTheDocument();
  });

  it('shows the steps a power off could not send over the off screen, Fix for admins', async () => {
    const { push } = setup({ state: activityState('1002', 3) });
    await screen.findByRole('heading', { name: 'Turning off…' });
    push({ activityProgress: stepFrame('-1', 1, 1, 'Amp PowerOff', -1) });
    push({ activityState: activityState('-1', 0), activityProgress: null });
    push({ activityProgress: completedFrame('-1', 1) });

    expect(screen.getByRole('heading', { name: 'Everything’s off' })).toBeInTheDocument();
    expect(screen.getByRole('alert')).toHaveTextContent('1 step of turning off was not sent.');
    expect(screen.getByRole('link', { name: 'Fix' })).toHaveAttribute(
      'href',
      '#/activities/1002/edit',
    );
    expect(screen.queryByRole('button', { name: 'Retry' })).toBeNull();
    expect(screen.queryByRole('button', { name: 'Stop' })).toBeNull();
  });

  it('opens the running activity remote once the devices are read', async () => {
    let answer: (devices: typeof inventoryFixture.devices) => void = () => {};
    setup({
      state: activityState('1002', 2),
      devices: new Promise((resolve) => (answer = resolve)),
    });

    expect(await screen.findByRole('status')).toHaveTextContent('Loading…');
    answer(inventoryFixture.devices);
    expect(await screen.findByRole('heading', { name: 'Listen to Music' })).toBeInTheDocument();
    expect(screen.getByRole('link', { name: 'Media Player' })).toHaveAttribute(
      'href',
      '#/devices/2002',
    );
    expect(screen.getByRole('group', { name: 'Keypad' })).toBeInTheDocument();
  });

  it('names a running activity the list does not have yet by its id', async () => {
    setup({ state: activityState('1009', 2) });

    expect(await screen.findByRole('heading', { name: '1009' })).toBeInTheDocument();
    expect(screen.getByText('Running')).toBeInTheDocument();
  });
});
