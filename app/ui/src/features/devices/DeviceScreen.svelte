<script lang="ts">
  import gearIcon from '@phosphor-icons/core/assets/regular/gear-six.svg?raw';
  import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
  import searchIcon from '@phosphor-icons/core/assets/regular/magnifying-glass.svg?raw';
  import { tick, untrack } from 'svelte';
  import Chip from '../../lib/components/Chip.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import Menu, { type MenuItem } from '../../lib/components/Menu.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import SegmentedTabs from '../../lib/components/SegmentedTabs.svelte';
  import StatusDot from '../../lib/components/StatusDot.svelte';
  import { segmentTabId } from '../../lib/components/segmented-tabs';
  import TextField from '../../lib/components/TextField.svelte';
  import type { TopBarAction } from '../../lib/components/TopBar.svelte';
  import { t, type MessageKey } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { fillPattern } from '../../lib/router/match';
  import { getRouter } from '../../lib/router/router.svelte';
  import type { ScreenProps } from '../../lib/router/routes';
  import { appInventory, appSession } from '../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import type { PowerAction } from '../../lib/services/devices';
  import type { Device } from '../../lib/services/types';
  import { useTopBar } from '../shell/top-bar.svelte';
  import { CommandSender } from './command-sender.svelte';
  import CommandList from './CommandList.svelte';
  import DeviceRemote from './DeviceRemote.svelte';
  import {
    deviceCommands,
    matcher,
    powerCommands,
    powerState,
    shownState,
    stateDetails,
  } from './devices';
  import InventoryGate from './InventoryGate.svelte';
  import SendStatus from './SendStatus.svelte';

  /**
   * A device's page (docs/UI_DESIGN.md 7.5), at `/devices/<id>` on its Remote tab and
   * `/devices/<id>/commands` on its Commands tab: its name, settings and power in the top bar,
   * its state, and its commands sent straight to it, outside any activity.
   */
  interface Props extends ScreenProps {
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow' | 'device'>;
    hub?: Pick<HubStore, 'connection' | 'deviceStates'>;
    session?: Pick<SessionStore, 'role'>;
    sender?: Pick<CommandSender, 'send' | 'status'>;
  }

  let {
    params,
    inventory = appInventory(),
    hub = getHub(),
    session = appSession(),
    sender = new CommandSender(),
  }: Props = $props();

  const router = getRouter();
  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();

  type View = 'remote' | 'commands';
  const VIEW_PATHS: Record<View, string> = {
    remote: '/devices/:id',
    commands: '/devices/:id/commands',
  };
  const POWER_LABELS: Record<PowerAction, MessageKey> = {
    on: 'devices.turn_on',
    off: 'terms.turn_off',
    toggle: 'devices.toggle_power',
  };

  const id = $derived(params['id'] ?? '');
  const device = $derived(inventory.device(id));
  const unreachable = $derived(hub.connection === 'unreachable');
  const view = $derived<View>(router.route?.name === 'device-commands' ? 'commands' : 'remote');
  const power = $derived(device ? powerCommands(device) : {});
  const powerItems = $derived<MenuItem[]>(
    (Object.keys(power) as PowerAction[]).map((action) => ({
      id: action,
      label: t(POWER_LABELS[action]),
      disabled: unreachable,
    })),
  );

  let query = $state('');
  // The shell keeps this screen when only the device changes (#/devices/2 typed over
  // #/devices/1): the next device opens with an empty search and no status line. The id, not
  // `params`: every navigation brings a new `params`, a switch of tab included.
  $effect.pre(() => {
    void id;
    untrack(() => {
      query = '';
      sender.status = '';
    });
  });
  const commands = $derived(device ? deviceCommands(device) : []);
  const found = $derived.by(() => {
    const matches = matcher(query);
    return commands.filter(({ command }) => matches(command.name));
  });

  const gearPaths = phosphorPaths(gearIcon);
  const powerPaths = phosphorPaths(powerIcon);
  const searchPaths = phosphorPaths(searchIcon);

  function sendPower(action: string): void {
    const command = power[action as PowerAction];
    if (device && command) void sender.send(device, command);
  }

  /**
   * Shows a tab. A tab, not a page: Back still leaves the device, and the focus stays where it
   * is. From a button inside the panel that goes away (`focusTab`), it moves to the tab shown.
   */
  async function show(next: View, focusTab = false): Promise<void> {
    await router.navigate(fillPattern(VIEW_PATHS[next], params), {
      replace: true,
      keepFocus: true,
    });
    if (!focusTab) return;
    await tick();
    document.getElementById(segmentTabId('device-view', next))?.focus();
  }

  useTopBar(() => {
    const actions: TopBarAction[] = [];
    // Device settings are for administrators; the route refuses the others too.
    if (device && session.role === 'admin') {
      actions.push({
        id: 'settings',
        label: t('screen.device_settings'),
        icon: settingsGlyph,
        onclick: () => void router.navigate(fillPattern('/devices/:id/settings', params)),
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

{#snippet page(device: Device)}
  {@const state = shownState(hub, device.id)}
  {@const power = powerState(state)}
  {#if power}
    <ul class="state-strip" aria-label={t('devices.state')}>
      <li class="power"><StatusDot label={power.label} tone={power.tone} /></li>
      {#each stateDetails(state, true) as detail, index (index)}
        <li><Chip label={detail} /></li>
      {/each}
    </ul>
  {/if}

  <SegmentedTabs
    id="device-view"
    label={t('devices.views')}
    segments={[
      { id: 'remote', label: t('terms.remote') },
      { id: 'commands', label: t('devices.commands_tab', { count: commands.length }) },
    ]}
    selected={view}
    onselect={(segment) => void show(segment as View)}
    panelId={(id) => `device-view-${id}`}
  />

  <div
    class="panel"
    role="tabpanel"
    id={`device-view-${view}`}
    aria-labelledby={segmentTabId('device-view', view)}
  >
    {#if view === 'remote'}
      <DeviceRemote {device} onshowcommands={() => void show('commands', true)} />
    {:else if commands.length === 0}
      <EmptyState message={t('devices.no_commands')} />
    {:else}
      <TextField type="search" label={t('devices.search_commands')} bind:value={query} />
      {#if found.length > 0}
        <section>
          <SectionLabel label={t('devices.commands')} id="device-commands-label" />
          <CommandList
            matches={found}
            labelledby="device-commands-label"
            {sender}
            disabled={unreachable}
          />
        </section>
      {:else}
        <EmptyState message={t('devices.no_command_match', { query: query.trim() })}>
          {#snippet icon()}<Icon paths={searchPaths} />{/snippet}
        </EmptyState>
      {/if}
    {/if}
  </div>
  <!-- Outside the panel: a power press from the top bar is announced on either tab. -->
  <SendStatus {sender} />
{/snippet}

{#snippet settingsGlyph()}<Icon paths={gearPaths} />{/snippet}
{#snippet powerGlyph()}<Icon paths={powerPaths} />{/snippet}

{#snippet powerMenu()}
  <Menu label={t('devices.power')} items={powerItems} onselect={sendPower}>
    {#snippet trigger()}<Icon paths={powerPaths} />{/snippet}
  </Menu>
{/snippet}

<style>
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
</style>
