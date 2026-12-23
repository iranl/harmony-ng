<script lang="ts">
  import gearIcon from '@phosphor-icons/core/assets/regular/gear-six.svg?raw';
  import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
  import searchIcon from '@phosphor-icons/core/assets/regular/magnifying-glass.svg?raw';
  import { onDestroy, untrack } from 'svelte';
  import Chip from '../../lib/components/Chip.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import Menu, { type MenuItem } from '../../lib/components/Menu.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import SegmentedTabs from '../../lib/components/SegmentedTabs.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import StatusDot from '../../lib/components/StatusDot.svelte';
  import { segmentTabId } from '../../lib/components/segmented-tabs';
  import TextField from '../../lib/components/TextField.svelte';
  import type { TopBarAction } from '../../lib/components/TopBar.svelte';
  import { formatNumber, t, type MessageKey } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { fillPattern } from '../../lib/router/match';
  import { getRouter } from '../../lib/router/router.svelte';
  import type { ScreenProps } from '../../lib/router/routes';
  import { appHubHttp, appInventory, appSession } from '../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import { powerCommands, type PowerAction } from '../../lib/services/devices';
  import type { Device, DeviceCommand } from '../../lib/services/types';
  import { useTopBar } from '../shell/top-bar.svelte';
  import { createWindowSize, type WindowSize } from '../shell/window-size.svelte';
  import { CommandSender } from './command-sender.svelte';
  import Button from '../../lib/components/Button.svelte';
  import { isMacro, macroTargets } from '../../lib/services/commands';
  import type { HubHttpClient } from '../../lib/services/http';
  import CommandEditor from './CommandEditor.svelte';
  import CommandList from './CommandList.svelte';
  import MacroEditor from './MacroEditor.svelte';
  import EquipmentPanel from './EquipmentPanel.svelte';
  import { panelFor, equipmentPath } from './equipment-panel';
  import DeviceRemote from './DeviceRemote.svelte';
  import {
    choiceKey,
    commandMatches,
    commandsEditable,
    deviceCommands,
    deviceProperties,
    keptChoice,
    onTransport,
    matcher,
    powerState,
    shownState,
    stateDetails,
    switchableDevices,
    transportChoices,
    type TransportChoice,
  } from './devices';
  import { creatableChoices } from './add/add-command';
  import InventoryGate from './InventoryGate.svelte';
  import RemoteLimitNotice from './RemoteLimitNotice.svelte';
  import SendStatus from './SendStatus.svelte';
  import SendAllSheet from './tools/SendAllSheet.svelte';

  /**
   * A device's page (docs/UI_DESIGN.md 7.5), at `/devices/<id>` on its Remote tab and
   * `/devices/<id>/commands` on its Commands tab: its name and power in the top bar,
   * its state, and its commands sent straight to it, outside any activity. Administrators also
   * set how a held key repeats each command and edit the device's sequences there.
   */
  interface Props extends ScreenProps {
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow' | 'device'>;
    hub?: Pick<HubStore, 'connection' | 'deviceStates'>;
    session?: Pick<SessionStore, 'role'>;
    sender?: CommandSender;
    /** The client the command editors save with, and the remote reads its layout with. */
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    windowSize?: WindowSize;
  }

  let {
    params,
    inventory = appInventory(),
    hub = getHub(),
    session = appSession(),
    sender = new CommandSender(),
    http = appHubHttp,
    // A window without media queries (jsdom) is a narrow one.
    windowSize = typeof window.matchMedia === 'function' ? createWindowSize() : undefined,
  }: Props = $props();

  const router = getRouter();
  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();
  onDestroy(() => windowSize?.destroy());

  type View = 'controls' | 'remote' | 'commands';
  const VIEW_PATHS: Record<View, string> = {
    controls: '/devices/:id/controls',
    remote: '/devices/:id',
    commands: '/devices/:id/commands',
  };
  const ADD_PATH = '/devices/:id/commands/add/:transport';
  const POWER_LABELS: Record<PowerAction, MessageKey> = {
    on: 'devices.turn_on',
    off: 'terms.turn_off',
    toggle: 'devices.toggle_power',
  };

  const id = $derived(params['id'] ?? '');
  const device = $derived(inventory.device(id));
  const unreachable = $derived(hub.connection === 'unreachable');
  const panel = $derived(device ? panelFor(device) : null);
  const view = $derived<View>(
    router.route?.name === 'device-commands'
      ? 'commands'
      : router.route?.name === 'device-controls' && panel
        ? 'controls'
        : 'remote',
  );
  const power = $derived(device ? powerCommands(device) : {});
  const powerItems = $derived<MenuItem[]>(
    (Object.keys(power) as PowerAction[]).map((action) => ({
      id: action,
      label: t(POWER_LABELS[action]),
      disabled: unreachable,
    })),
  );

  let query = $state('');
  // A combined device's commands of one transport, picked with the chips; all without a pick. The
  // pick is also what the editors that add a command (lots 15 and 16) save the command over.
  let picked = $state<TransportChoice | null>(null);
  const admin = $derived(session.role === 'admin');
  const expanded = $derived(windowSize?.current === 'expanded');
  const settingsPath = $derived(fillPattern('/devices/:id/settings', { id }));
  // The command editors: a command, or a sequence (new while `macro` is null).
  let editing = $state<DeviceCommand | null>(null);
  let macroOpen = $state(false);
  let macro = $state<DeviceCommand | null>(null);
  let sendAllOpen = $state(false);

  function editCommand(command: DeviceCommand): void {
    if (isMacro(command)) editMacro(command);
    else editing = command;
  }

  function editMacro(command: DeviceCommand | null): void {
    macro = command;
    macroOpen = true;
  }
  // The shell keeps this screen when only the device changes (#/devices/2 typed over
  // #/devices/1): the next device opens with an empty search and no status line. The id, not
  // `params`: every navigation brings a new `params`, a switch of tab included.
  $effect.pre(() => {
    void id;
    untrack(() => {
      query = '';
      picked = null;
      sender.clearStatus();
      editing = null;
      macroOpen = false;
      sendAllOpen = false;
    });
  });
  const commands = $derived(device ? deviceCommands(device) : []);
  const choices = $derived(device ? transportChoices(device) : []);
  // A pick the device no longer offers after a reload lets go, or the list would stay filtered
  // with no chip left to clear it; for good, so a later reload that brings it back does not.
  const pick = $derived(keptChoice(choices, picked));
  // Where Add command opens: the transport picked, else the device's first one it can add to.
  const addTo = $derived.by(() => {
    const creatable = admin && device ? creatableChoices(device) : [];
    const target =
      (pick && creatable.find((each) => choiceKey(each) === choiceKey(pick))) ?? creatable[0];
    return target && fillPattern(ADD_PATH, { id, transport: choiceKey(target) });
  });
  $effect(() => {
    if (pick === null) picked = null;
  });
  const found = $derived.by(() => {
    const matches = matcher(query);
    return commands.filter(
      ({ device, command }) =>
        commandMatches(matches, device, command, inventory.devices ?? []) &&
        (pick === null || onTransport(device, command, pick)),
    );
  });
  // How many commands the search keeps: the list itself may run to several hundred.
  const countHint = $derived(
    query.trim() === '' && pick === null
      ? t('counts.commands', { count: commands.length })
      : t('devices.commands_matching', {
          shown: formatNumber(found.length),
          count: commands.length,
        }),
  );

  const gearPaths = phosphorPaths(gearIcon);
  const powerPaths = phosphorPaths(powerIcon);
  const searchPaths = phosphorPaths(searchIcon);

  function sendPower(action: string): void {
    const command = power[action as PowerAction];
    if (device && command) void sender.send(device, command);
  }

  /**
   * Opens another device on the same tab, as a new page: Back comes back to this one. The field
   * keeps the focus, as the screen stays: the arrows of a closed select step through the devices.
   */
  function switchTo(next: string): void {
    if (next !== id) {
      const target = inventory.device(next);
      void router.navigate(
        view === 'controls' && target
          ? equipmentPath(target)
          : fillPattern(VIEW_PATHS[view], { id: next }),
        { keepFocus: true },
      );
    }
  }

  /** Shows a tab. A tab, not a page: Back still leaves the device, and the focus stays. */
  async function show(next: View): Promise<void> {
    await router.navigate(fillPattern(VIEW_PATHS[next], params), {
      replace: true,
      keepFocus: true,
    });
  }

  useTopBar(() => {
    const actions: TopBarAction[] = [];
    // On an expanded window the settings are under the tabs, with their name.
    if (admin && device && !expanded) {
      actions.push({
        id: 'settings',
        label: t('devices.settings'),
        icon: gearGlyph,
        onclick: () => void router.navigate(settingsPath),
      });
    }
    // One power command is a button; more open a menu.
    if (powerItems.length === 1) {
      actions.push({
        id: 'power',
        label: powerItems[0].label,
        icon: powerGlyph,
        disabled: unreachable,
        onclick: () => sendPower(powerItems[0].id),
      });
    }
    return { title: device?.name, actions, menu: powerItems.length > 1 ? powerMenu : undefined };
  });
</script>

<InventoryGate {inventory}>
  {#if device}
    {@render page(device)}
  {:else}
    <EmptyState message={t('devices.not_found')} />
  {/if}
</InventoryGate>

{#snippet addButton()}
  <Button variant="tonal" href={`#${addTo}`}>{t('command_add.action')}</Button>
{/snippet}

{#snippet picker(device: Device)}
  <SelectField
    label={t('terms.device')}
    options={switchableDevices(inventory.devices ?? [device], device).map((each) => ({
      value: each.id,
      label: each.name,
    }))}
    value={device.id}
    onchange={switchTo}
  />
{/snippet}

{#snippet stateStrip(device: Device)}
  {@const state = shownState(hub, device.id)}
  {@const power = powerState(state, device)}
  {#if power}
    <ul class="state-strip" aria-label={t('devices.state')}>
      <li class="power"><StatusDot label={power.label} tone={power.tone} /></li>
      {#each stateDetails(state, true, device) as detail, index (index)}
        <li><Chip label={detail} /></li>
      {/each}
    </ul>
  {/if}
{/snippet}

{#snippet tabs()}
  <SegmentedTabs
    id="device-view"
    label={t('devices.views')}
    segments={[
      { id: 'remote', label: t('terms.remote') },
      ...(panel ? [{ id: 'controls', label: t('equipment.controls') }] : []),
      { id: 'commands', label: t('devices.commands_tab', { count: commands.length }) },
    ]}
    selected={view}
    onselect={(segment) => void show(segment as View)}
    panelId={(id) => `device-view-${id}`}
  />
{/snippet}

{#snippet page(device: Device)}
  {#if expanded}
    <div class="header">
      <div class="header-row">
        {@render picker(device)}
        {@render tabs()}
      </div>
      <div class="header-about">
        <div class="header-row">
          <p class="properties">{deviceProperties(device)}</p>
          {@render stateStrip(device)}
        </div>
        {#if admin}
          <Button variant="outlined" size="small" href={`#${settingsPath}`} class="settings">
            <Icon paths={gearPaths} size={20} />{t('devices.settings')}
          </Button>
        {/if}
      </div>
    </div>
  {:else}
    <div class="selector" class:controls={view === 'controls'}>
      <div class="identity">
        {@render picker(device)}
        <p class="properties">{deviceProperties(device)}</p>
      </div>
      {@render stateStrip(device)}
      {@render tabs()}
    </div>
  {/if}
  <div
    class="panel"
    role="tabpanel"
    id={`device-view-${view}`}
    aria-labelledby={segmentTabId('device-view', view)}
  >
    {#if view === 'controls' && panel}
      {#key device.id}
        <EquipmentPanel {device} {panel} {sender} disabled={unreachable} />
      {/key}
    {:else if view === 'remote'}
      <!-- The remote of another device starts afresh: its modes, its layout. -->
      {#key device.id}
        <DeviceRemote {device} {http} {sender} />
      {/key}
    {:else if commands.length === 0}
      <EmptyState message={t('devices.no_commands')} action={addTo ? addButton : undefined} />
    {:else}
      <RemoteLimitNotice {device} />
      <div class="tools">
        <TextField
          type="search"
          label={t('devices.search_commands')}
          hint={countHint}
          bind:value={query}
        />
        <Button variant="tonal" disabled={unreachable} onclick={() => (sendAllOpen = true)}>
          {t('ir_tools.send_all')}
        </Button>
        {#if addTo}{@render addButton()}{/if}
        {#if admin && commandsEditable(device)}
          <Button
            variant="tonal"
            disabled={macroTargets(commands.map(({ command }) => command)).length === 0}
            onclick={() => editMacro(null)}
          >
            {t('commands.new_macro')}
          </Button>
        {/if}
      </div>
      {#if choices.length > 1}
        <div class="transports" role="group" aria-label={t('commands.transport_filter')}>
          {#each choices as choice (choiceKey(choice))}
            <Chip
              variant="filter"
              label={choice.label}
              selected={pick !== null && choiceKey(pick) === choiceKey(choice)}
              onchange={(on) => (picked = on ? choice : null)}
            />
          {/each}
        </div>
      {/if}
      {#if found.length > 0}
        <section>
          <SectionLabel label={t('devices.commands')} id="device-commands-label" />
          <CommandList
            matches={found}
            labelledby="device-commands-label"
            {sender}
            disabled={unreachable}
            onedit={admin && commandsEditable(device) ? editCommand : undefined}
            devices={inventory.devices ?? []}
          />
        </section>
      {:else}
        <EmptyState
          message={query.trim() === ''
            ? t('commands.none_on_transport')
            : t('devices.no_command_match', { query: query.trim() })}
        >
          {#snippet icon()}<Icon paths={searchPaths} />{/snippet}
        </EmptyState>
      {/if}
    {/if}
  </div>
  <!-- The Remote tab has its own line, under the keypad. -->
  {#if view === 'commands'}
    <SendStatus {sender} />
  {/if}

  <!-- A run, and what it said, belong to one device. -->
  {#key device.id}
    <SendAllSheet
      open={sendAllOpen}
      {device}
      disabled={unreachable}
      onclose={() => (sendAllOpen = false)}
      {http}
      devices={inventory.devices ?? []}
    />
  {/key}

  {#if admin}
    <CommandEditor {device} command={editing} onclose={() => (editing = null)} {http} {inventory} />
    <MacroEditor
      {device}
      open={macroOpen}
      {macro}
      onclose={() => (macroOpen = false)}
      {sender}
      {http}
      {inventory}
    />
  {/if}
{/snippet}

{#snippet gearGlyph()}<Icon paths={gearPaths} />{/snippet}

{#snippet powerGlyph()}<Icon paths={powerPaths} />{/snippet}

{#snippet powerMenu()}
  <Menu label={t('devices.power')} items={powerItems} onselect={sendPower}>
    {#snippet trigger()}<Icon paths={powerPaths} />{/snippet}
  </Menu>
{/snippet}

<style>
  /* An expanded window: the picker and the tabs on one row, the same on every tab. It wraps only
     when the text is too large for one row. */
  .header {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    max-width: 720px;
  }

  .header-row {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2) var(--space-3);
  }

  /* The tabs' track is higher than the field by its padding: centred on it, under the label. */
  .header > .header-row {
    align-items: flex-end;
  }
  .header-row > :global(.field) {
    flex: 1 1 12rem;
    margin-bottom: var(--space-1);
  }

  /* Room for the longest language beside the picker at 840 px, in a wide font too. */
  .header-row :global(.segment) {
    padding-inline: var(--space-4);
  }

  /* Each tab keeps the room of its bold label, so choosing one moves nothing. */
  .header-row :global(.segment)::after {
    content: attr(data-label);
    display: block;
    height: 0;
    overflow: hidden;
    font-weight: 600;
    visibility: hidden;
  }

  /* Many states wrap beside the settings, which keep their place. */
  .header-about {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
  }

  .header-row .state-strip {
    margin: 0;
  }

  .header-about > :global(.settings) {
    flex: none;
  }

  .controls {
    display: flex;
    align-items: flex-end;
    justify-content: space-between;
    gap: var(--space-3);
    flex-wrap: wrap;
  }
  .controls .identity {
    flex: 1 1 16rem;
    max-width: 100%;
    min-width: 0;
  }
  .controls :global(.segmented-tabs) {
    flex: 1 1 auto;
  }
  .controls :global(.segment) {
    flex: 1 1 auto;
    padding-inline: 8px;
    overflow-wrap: anywhere;
  }
  .controls .state-strip {
    order: 3;
    flex-basis: 100%;
    margin: 0;
  }
  .identity {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    max-width: 20rem;
  }

  .properties {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .state-strip {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
    margin: 0 0 var(--space-4);
    padding: 0;
    list-style: none;
  }

  .power {
    margin-inline-end: var(--space-2);
  }

  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    margin-top: var(--space-4);
  }

  /* The search takes the row; the buttons sit beside it, or under it on a narrow screen. */
  .tools {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    gap: var(--space-2);
  }

  .transports {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .tools > :global(:first-child) {
    flex: 1 1 16rem;
  }
</style>
