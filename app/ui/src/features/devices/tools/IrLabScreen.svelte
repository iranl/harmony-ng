<script lang="ts">
  import { untrack } from 'svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appInventory } from '../../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import InventoryGate from '../InventoryGate.svelte';
  import { CommandRun, keyedCommands, runnableCommands } from './command-run.svelte';
  import CommandChecklist from './CommandChecklist.svelte';
  import CommandRunPanel from './CommandRunPanel.svelte';

  /**
   * The IR lab (docs/UI_DESIGN.md 7.5, Tools; `frontend/`'s `views/setup/ir-lab.js`): ticks some
   * commands of a device and sends them one after another with a gap, to find its discrete codes
   * (power, inputs, picture modes) while watching it.
   */
  interface Props {
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow'>;
    hub?: Pick<HubStore, 'connection'>;
    run?: CommandRun;
  }

  let { inventory = appInventory(), hub = getHub(), run = new CommandRun() }: Props = $props();

  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();

  const devices = $derived(
    (inventory.devices ?? []).filter(
      (device) => runnableCommands(device, inventory.devices ?? []).length > 0,
    ),
  );
  let deviceId = $state('');
  const device = $derived(devices.find(({ id }) => id === deviceId) ?? devices[0]);
  const commands = $derived(
    device ? keyedCommands(runnableCommands(device, inventory.devices ?? [])) : [],
  );
  let chosen = $state.raw<ReadonlySet<string>>(new Set());
  /** The device the ticks belong to. */
  let chosenFor: string | undefined;

  // Another device starts with every command ticked. The same device read again (another
  // client's edit) keeps the ticks of the commands it still has.
  $effect.pre(() => {
    const id = device?.id;
    const keys = commands.map(({ key }) => key);
    untrack(() => {
      chosen = new Set(id === chosenFor ? keys.filter((key) => chosen.has(key)) : keys);
      chosenFor = id;
    });
  });

  const picked = $derived(
    commands.filter(({ key }) => chosen.has(key)).map(({ command }) => command),
  );
</script>

<InventoryGate {inventory}>
  {#if !device}
    <EmptyState message={t('ir_tools.no_devices')} />
  {:else}
    <div class="screen">
      <p class="intro">{t('ir_tools.lab_intro')}</p>
      <SelectField
        label={t('terms.device')}
        options={devices.map(({ id, name }) => ({ value: id, label: name }))}
        value={device.id}
        disabled={run.running}
        onchange={(id) => (deviceId = id)}
      />
      <CommandChecklist
        label={t('ir_tools.commands')}
        {commands}
        {chosen}
        disabled={run.running}
        onchange={(next) => (chosen = next)}
      />
      <CommandRunPanel
        {run}
        {device}
        commands={picked}
        disabled={hub.connection === 'unreachable'}
      />
    </div>
  {/if}
</InventoryGate>

<style>
  .screen {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .intro {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
  }
</style>
