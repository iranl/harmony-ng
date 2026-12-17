<script lang="ts">
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import Button from '../../../lib/components/Button.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { isMacro } from '../../../lib/services/commands';
  import type { Device, DeviceCommand } from '../../../lib/services/types';
  import { irAlternative, matcher, type TransportChoice } from '../devices';
  import { hasCatalogued } from './add-command';
  import CreatorStatus from './CreatorStatus.svelte';
  import { CreatorRequest } from './request.svelte';

  /**
   * The plugin's catalogue of commands (UI_INVENTORY 7.4.10, legacy `#addModePluginPresets`):
   * filtered by name or code, each added with its range and infrared alternative, or all those
   * shown that the device does not have at once; one it has in that slot is marked. A sequence of
   * the plugin is added with its steps.
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    plugin: string;
    commands: readonly DeviceCommand[];
    add: (command: DeviceCommand) => Promise<string>;
    addAll: (commands: readonly DeviceCommand[]) => Promise<string>;
  }

  let { device, choice, plugin, commands, add, addAll }: Props = $props();

  let query = $state('');
  const request = new CreatorRequest();
  const plusPaths = phosphorPaths(plusIcon);
  const missing = $derived(commands.filter((command) => !hasCatalogued(device, choice, command)));
  const shown = $derived.by(() => {
    const matches = matcher(query);
    return commands.filter(({ name, keyCode }) => matches(name) || matches(keyCode));
  });
  // What Add all adds: what the filter shows, and the device lacks.
  const addable = $derived(shown.filter((command) => missing.includes(command)));

  /** The IR pill of an entry with an infrared alternative, read against the plugin's settings. */
  function irBadge(command: DeviceCommand) {
    const ir = irAlternative(device, { ...command, transport: 'plugin', plugin });
    return ir ? [{ label: t('devices.transport_ir'), active: ir.on }] : [];
  }
</script>

{#if commands.length === 0}
  <EmptyState message={t('command_add.plugin_none')} />
{:else}
  <div class="tools">
    <TextField type="search" label={t('command_add.plugin_filter')} bind:value={query} />
    <Button
      variant="tonal"
      disabled={request.busy || addable.length === 0}
      onclick={() => void request.run(() => addAll(addable))}
    >
      {t('command_add.add_all', { count: addable.length })}
    </Button>
  </div>
  <CreatorStatus {request} />
  {#if shown.length > 0}
    <ListGroup label={t('command_add.plugin_catalogue')}>
      {#each shown as command (command.name)}
        {@const added = !missing.includes(command)}
        <ListRow
          title={command.name}
          subtitle={isMacro(command)
            ? t('commands.macro_steps_count', { count: command.macroSteps?.length ?? 0 })
            : command.keyCode}
          badges={[...irBadge(command), ...(added ? [{ label: t('command_add.added') }] : [])]}
        >
          {#snippet trailing()}
            {#if !added}
              <IconButton
                variant="ghost"
                aria-label={t('command_add.add_key', { key: command.name })}
                disabled={request.busy}
                icon={plusGlyph}
                onclick={() => void request.run(() => add(command))}
              />
            {/if}
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {:else}
    <EmptyState message={t('command_add.plugin_no_match', { query: query.trim() })} />
  {/if}
{/if}

{#snippet plusGlyph()}<Icon paths={plusPaths} size={20} />{/snippet}

<style>
  .tools {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    gap: var(--space-2);
  }

  .tools > :global(:first-child) {
    flex: 1 1 16rem;
  }
</style>
