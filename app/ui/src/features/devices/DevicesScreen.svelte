<script lang="ts">
  import eyeSlashIcon from '@phosphor-icons/core/assets/regular/eye-slash.svg?raw';
  import flaskIcon from '@phosphor-icons/core/assets/regular/flask.svg?raw';
  import mergeIcon from '@phosphor-icons/core/assets/regular/git-merge.svg?raw';
  import keyboardIcon from '@phosphor-icons/core/assets/regular/keyboard.svg?raw';
  import searchIcon from '@phosphor-icons/core/assets/regular/magnifying-glass.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import waveformIcon from '@phosphor-icons/core/assets/regular/waveform.svg?raw';
  import devicesIcon from '@phosphor-icons/core/assets/regular/television.svg?raw';
  import imagesIcon from '@phosphor-icons/core/assets/regular/images.svg?raw';
  import Button from '../../lib/components/Button.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import MoveButtons from '../../lib/components/MoveButtons.svelte';
  import ReorderToggle from '../../lib/components/ReorderToggle.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../lib/components/snackbar.svelte.js';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { getRouter } from '../../lib/router/router.svelte';
  import { appHubHttp, appInventory, appSession } from '../../lib/services/app-hub';
  import { reorderDevices, saveDevice } from '../../lib/services/devices';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import { errorMessage } from '../../lib/util/errors';
  import { keepFocusOnMove } from '../../lib/util/keep-focus.svelte';
  import CatalogMatchSheet from '../icons/CatalogMatchSheet.svelte';
  import { rowActionsWindow } from '../remote/wide-window.svelte';
  import { CommandSender } from './command-sender.svelte';
  import CommandList from './CommandList.svelte';
  import DeviceRow from './DeviceRow.svelte';
  import SendStatus from './SendStatus.svelte';
  import { hiddenDevices, movedDeviceOrder, searchDevices, shownDevices } from './devices';
  import InventoryGate from './InventoryGate.svelte';

  /**
   * The Devices tab (docs/UI_DESIGN.md 7.5): every device the Hub has, but those set to "Hide in
   * Devices", which the last row opens, and one search over the shown devices and their commands.
   * A command found is sent from here, without opening its device. Admins add devices from the
   * round "+". The device tools follow the list.
   */
  interface Props {
    http?: Pick<HubHttpClient, 'post'>;
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow'>;
    hub?: Pick<HubStore, 'connection' | 'deviceStates'>;
    sender?: Pick<CommandSender, 'send' | 'status'>;
    session?: Pick<SessionStore, 'role'>;
    snackbar?: Pick<SnackbarService, 'show'>;
    /** Whether the rows have room for all their buttons. */
    wide?: { readonly current: boolean };
  }

  let {
    http = appHubHttp,
    inventory = appInventory(),
    hub = getHub(),
    sender = new CommandSender(),
    session = appSession(),
    snackbar = appSnackbar(),
    wide = rowActionsWindow(),
  }: Props = $props();

  const router = getRouter();

  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();

  let query = $state('');
  const searching = $derived(query.trim() !== '');
  const shown = $derived(shownDevices(inventory.devices ?? []));
  const hiddenCount = $derived(hiddenDevices(inventory.devices ?? []).length);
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
  const mergePaths = phosphorPaths(mergeIcon);
  const eyeSlashPaths = phosphorPaths(eyeSlashIcon);
  const imagesPaths = phosphorPaths(imagesIcon);
  let moving = $state(false);
  let reordering = $state(false);
  const canMove = $derived(canAdd && !searching && results.devices.length > 1);

  keepFocusOnMove(() => results.devices);
  let matching = $state(false);

  /** Stores a picture from the catalog as the device's icon (issue #1115). */
  async function saveIcon(id: string, filename: string): Promise<void> {
    await saveDevice(http, id, { icon: filename });
  }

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
      await inventory.load().catch(() => undefined);
      moving = false;
    }
  }
</script>

<div class="screen">
  <ScreenTitle title={t('nav.devices')}>
    {#snippet action()}
      <div class="title-actions">
        {#if canMove && !wide.current}<ReorderToggle bind:pressed={reordering} />{/if}
        {#if canAdd}
          <IconButton
            aria-label={t('device_new.add')}
            onclick={() => void router.navigate('/devices/new')}
          >
            {#snippet icon()}<Icon paths={plusPaths} size={20} />{/snippet}
          </IconButton>
        {/if}
      </div>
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
      {@render hiddenGroup()}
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
              {#snippet moves()}
                <MoveButtons
                  name={device.name}
                  first={index === 0}
                  last={index === results.devices.length - 1}
                  onmove={(delta) => void move(index, delta)}
                />
              {/snippet}
              <DeviceRow
                {device}
                {hub}
                trailing={canMove && (wide.current || reordering) ? moves : undefined}
              />
            {/each}
            {#if hiddenCount > 0 && !searching}{@render hiddenRow()}{/if}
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
        {@render hiddenGroup()}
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
        {#if canAdd}
          <ListRow
            title={t('icons.match_open')}
            subtitle={t('icons.match_subtitle')}
            onclick={() => (matching = true)}
            chevron
          >
            {#snippet leading()}
              <IconTile>
                {#snippet icon()}<Icon paths={imagesPaths} />{/snippet}
              </IconTile>
            {/snippet}
          </ListRow>
        {/if}
        <!-- The capture mode is admin only (docs/API.md 5.5). -->
        {#if session.role === 'admin'}
          {@render toolRow(
            t('screen.capture_monitor'),
            t('ir_tools.capture_subtitle'),
            '/devices/tools/capture',
            capturePaths,
          )}
          {@render toolRow(
            t('screen.combine_devices'),
            t('ir_tools.combine_subtitle'),
            '/devices/tools/combine',
            mergePaths,
          )}
        {/if}
      </ListGroup>
    </section>
  {/if}
</div>

{#if matching}
  <CatalogMatchSheet
    open={matching}
    kind="device"
    items={inventory.devices ?? []}
    save={saveIcon}
    onclose={() => {
      matching = false;
      void inventory.load().catch(() => undefined);
    }}
  />
{/if}

{#snippet toolRow(title: string, subtitle: string, path: string, paths: readonly string[])}
  <ListRow {title} {subtitle} href={`#${path}`} chevron>
    {#snippet leading()}
      <IconTile>
        {#snippet icon()}<Icon {paths} />{/snippet}
      </IconTile>
    {/snippet}
  </ListRow>
{/snippet}

<!-- Under a message that takes the place of the list. -->
{#snippet hiddenGroup()}
  {#if hiddenCount > 0}
    <ListGroup label={t('nav.devices')}>{@render hiddenRow()}</ListGroup>
  {/if}
{/snippet}

{#snippet hiddenRow()}
  <ListRow
    title={t('devices.hidden_count', { count: hiddenCount })}
    href="#/devices/hidden"
    chevron
  >
    {#snippet leading()}
      <IconTile>
        {#snippet icon()}<Icon paths={eyeSlashPaths} />{/snippet}
      </IconTile>
    {/snippet}
  </ListRow>
{/snippet}

<style>
  .screen {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .title-actions {
    display: flex;
    gap: var(--space-2);
  }
</style>
