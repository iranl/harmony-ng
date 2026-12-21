<script lang="ts">
  import eyeSlashIcon from '@phosphor-icons/core/assets/regular/eye-slash.svg?raw';
  import flaskIcon from '@phosphor-icons/core/assets/regular/flask.svg?raw';
  import keyboardIcon from '@phosphor-icons/core/assets/regular/keyboard.svg?raw';
  import menuIcon from '@phosphor-icons/core/assets/regular/dots-three-vertical.svg?raw';
  import searchIcon from '@phosphor-icons/core/assets/regular/magnifying-glass.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import waveformIcon from '@phosphor-icons/core/assets/regular/waveform.svg?raw';
  import devicesIcon from '@phosphor-icons/core/assets/regular/television.svg?raw';
  import Button from '../../lib/components/Button.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import Menu from '../../lib/components/Menu.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../lib/components/snackbar.svelte.js';
  import { t } from '../../lib/i18n/index.svelte';
  import { deviceIconPaths } from '../../lib/icons/item-icons';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { fillPattern } from '../../lib/router/match';
  import { getRouter } from '../../lib/router/router.svelte';
  import { appHubHttp, appInventory, appSession } from '../../lib/services/app-hub';
  import { reorderDevices } from '../../lib/services/devices';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import type { Device } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';
  import { CommandSender } from './command-sender.svelte';
  import CommandList from './CommandList.svelte';
  import SendStatus from './SendStatus.svelte';
  import {
    deviceSubtitle,
    movedDeviceOrder,
    searchDevices,
    shownDevices,
    shownState,
    transportBadge,
  } from './devices';
  import InventoryGate from './InventoryGate.svelte';

  /**
   * The Devices tab (docs/UI_DESIGN.md 7.5): every device the Hub has, but those set to "Hide in
   * Devices tab", and one search over the devices and their commands. A command found is sent
   * from here, without opening its device. Admins add devices from the round "+". The device
   * tools follow the list.
   */
  interface Props {
    http?: Pick<HubHttpClient, 'post'>;
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow'>;
    hub?: Pick<HubStore, 'connection' | 'deviceStates'>;
    sender?: Pick<CommandSender, 'send' | 'status'>;
    session?: Pick<SessionStore, 'role'>;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    http = appHubHttp,
    inventory = appInventory(),
    hub = getHub(),
    sender = new CommandSender(),
    session = appSession(),
    snackbar = appSnackbar(),
  }: Props = $props();

  const router = getRouter();

  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();

  let query = $state('');
  const searching = $derived(query.trim() !== '');
  const shown = $derived(shownDevices(inventory.devices ?? []));
  const results = $derived(searchDevices(shown, query, inventory.devices ?? shown));
  const unreachable = $derived(hub.connection === 'unreachable');
  const devicesPaths = phosphorPaths(devicesIcon);
  const searchPaths = phosphorPaths(searchIcon);
  const plusPaths = phosphorPaths(plusIcon);
  // The user role sends commands only: the Hub refuses it a new device (docs/API.md 11.5).
  const canAdd = $derived(session.role !== 'user');
  const labPaths = phosphorPaths(flaskIcon);
  const keyboardPaths = phosphorPaths(keyboardIcon);
  const capturePaths = phosphorPaths(waveformIcon);
  const eyeSlashPaths = phosphorPaths(eyeSlashIcon);
  const menuPaths = phosphorPaths(menuIcon);
  let moving = $state(false);

  /**
   * Moves the shown device at `index` one shown place up (-1) or down (+1) and stores the full
   * Hub order. The list is read again after either answer, so the rows show what the Hub holds.
   */
  async function move(index: number, delta: -1 | 1): Promise<void> {
    if (moving || searching) return;
    const order = movedDeviceOrder(inventory.devices ?? [], results.devices, index, delta);
    if (!order) return;
    const device = results.devices[index];
    moving = true;
    try {
      await reorderDevices(http, order);
    } catch (error) {
      showFailure(
        snackbar,
        t('devices.move_failed', { name: device?.name ?? '', error: errorMessage(error) }),
      );
    } finally {
      moving = false;
      await inventory.load().catch(() => undefined);
    }
  }
</script>

<div class="screen">
  <ScreenTitle title={t('nav.devices')}>
    {#snippet action()}
      {#if canAdd}
        <IconButton
          aria-label={t('device_new.add')}
          onclick={() => void router.navigate('/devices/new')}
        >
          {#snippet icon()}<Icon paths={plusPaths} size={20} />{/snippet}
        </IconButton>
      {/if}
    {/snippet}
  </ScreenTitle>

  <InventoryGate {inventory}>
    {#if shown.length === 0}
      <EmptyState
        message={t(inventory.devices?.length === 0 ? 'devices.none' : 'devices.all_hidden')}
      >
        {#snippet icon()}<Icon paths={devicesPaths} />{/snippet}
        {#snippet action()}
          {#if canAdd && inventory.devices?.length === 0}
            <Button href="#/devices/new">{t('device_new.add')}</Button>
          {/if}
        {/snippet}
      </EmptyState>
    {:else}
      <TextField type="search" label={t('devices.search')} bind:value={query} />

      {#if results.devices.length > 0}
        <!-- Without a search the screen title names the list; a search shows two sections. -->
        <section>
          {#if searching}<SectionLabel label={t('nav.devices')} id="devices-label" />{/if}
          <ListGroup
            label={searching ? undefined : t('nav.devices')}
            labelledby={searching ? 'devices-label' : undefined}
          >
            {#each results.devices as device, index (device.id)}
              {@render deviceRow(device, index)}
            {/each}
          </ListGroup>
        </section>
      {/if}

      {#if results.commands.length > 0}
        <section>
          <SectionLabel label={t('devices.commands')} id="commands-label" />
          <CommandList
            matches={results.commands}
            labelledby="commands-label"
            showDevice
            {sender}
            disabled={unreachable}
            devices={inventory.devices ?? []}
          />
        </section>
      {/if}

      {#if results.devices.length === 0 && results.commands.length === 0}
        <EmptyState message={t('devices.no_match', { query: query.trim() })}>
          {#snippet icon()}<Icon paths={searchPaths} />{/snippet}
        </EmptyState>
      {/if}
      <SendStatus {sender} />
    {/if}
  </InventoryGate>

  {#if !searching}
    <section>
      <SectionLabel label={t('ir_tools.title')} id="tools-label" />
      <ListGroup labelledby="tools-label">
        {@render toolRow(
          t('screen.ir_lab'),
          t('ir_tools.lab_subtitle'),
          '/devices/tools/ir-lab',
          labPaths,
        )}
        {@render toolRow(
          t('screen.bt_keyboard'),
          t('bt_tool.subtitle'),
          '/devices/tools/bt-keyboard',
          keyboardPaths,
        )}
        <!-- The capture mode is admin only (docs/API.md 5.5). -->
        {#if session.role === 'admin'}
          {@render toolRow(
            t('screen.capture_monitor'),
            t('ir_tools.capture_subtitle'),
            '/devices/tools/capture',
            capturePaths,
          )}
        {/if}
      </ListGroup>
    </section>
  {/if}
</div>

{#snippet toolRow(title: string, subtitle: string, path: string, paths: readonly string[])}
  <ListRow {title} {subtitle} href={`#${path}`} chevron>
    {#snippet leading()}
      <IconTile>
        {#snippet icon()}<Icon {paths} />{/snippet}
      </IconTile>
    {/snippet}
  </ListRow>
{/snippet}

{#snippet deviceRow(device: Device, index: number)}
  {@const href = `#${fillPattern('/devices/:id', { id: device.id })}`}
  <ListRow
    title={device.name}
    subtitle={deviceSubtitle(device, shownState(hub, device.id))}
    badge={transportBadge(device)}
    badges={device.hideOnRemote === true
      ? [{ label: t('devices.hidden_on_remote'), icon: eyeSlashPaths }]
      : []}
    {href}
  >
    {#snippet leading()}
      <IconTile>
        {#snippet icon()}<Icon paths={deviceIconPaths(device)} />{/snippet}
      </IconTile>
    {/snippet}
    {#snippet trailing()}
      {#if canAdd && !searching}
        <Menu
          label={t('devices.more', { name: device.name })}
          items={[
            { id: 'up', label: t('devices.move_up'), disabled: index === 0 || moving },
            {
              id: 'down',
              label: t('devices.move_down'),
              disabled: index === results.devices.length - 1 || moving,
            },
          ]}
          onselect={(id) => {
            if (id === 'up') void move(index, -1);
            else if (id === 'down') void move(index, 1);
          }}
        >
          {#snippet trigger()}<Icon paths={menuPaths} size={20} />{/snippet}
        </Menu>
      {/if}
      <!-- The row's own link is the accessible path: this is its mouse affordance, drawn as
           ListRow draws a chevron, in a padded target (9 px alone is easy to miss). ListRow
           keeps its chevron decoration-only beside a trailing control, so the row draws
           its own here, hidden from assistive technology and out of the tab order. -->
      <a class="row-chevron" {href} aria-hidden="true" tabindex="-1"></a>
    {/snippet}
  </ListRow>
{/snippet}

<style>
  .screen {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  /* The row chevron of the device rows: ListRow's arrow, in a target a mouse can hit. */
  .row-chevron {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: 0 0 auto;
    padding: 12px 6px 12px 10px;
  }

  .row-chevron::after {
    content: '';
    width: 9px;
    height: 9px;
    border-right: 2px solid var(--text-variant);
    border-bottom: 2px solid var(--text-variant);
    transform: rotate(-45deg);
  }
</style>
