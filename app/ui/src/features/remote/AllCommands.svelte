<script lang="ts">
  import { appStorage } from '../../lib/services/storage';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { CommandMatch } from '../devices/devices';
  import searchIcon from '@phosphor-icons/core/assets/regular/magnifying-glass.svg?raw';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { Device } from '../../lib/services/types';
  import CommandList from '../devices/CommandList.svelte';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import { deviceCommands, matcher } from '../devices/devices';

  /** Every command of the remote's devices, grouped by device, with a search (UI_INVENTORY 3.15). */
  interface Props {
    devices: readonly Device[];
    sender: Pick<CommandSender, 'send'>;
  }

  let { devices, sender }: Props = $props();

  const uid = $props.id();
  const searchPaths = phosphorPaths(searchIcon);
  let query = $state('');

  // Keep the preference local. Store no command payloads or credentials.
  const storage = appStorage();
  const scope = new URL(appHubHttp.baseUrl || '/', window.location.href).origin;
  function pinKey({ device, command }: CommandMatch) {
    return (
      'command-pin.' +
      JSON.stringify([
        scope,
        device.id,
        command.id ?? null,
        command.id == null ? command.name : null,
      ])
    );
  }
  // Keep rows in place under the pointer and keyboard focus until the next opening.
  const initial: Record<string, boolean> = {};
  function pinnedAtOpen(match: CommandMatch) {
    const key = pinKey(match);
    return (initial[key] ??= storage.get(key) === '1');
  }
  let changes = $state<Record<string, boolean>>({});
  const pins = {
    has(match: CommandMatch) {
      const key = pinKey(match);
      return changes[key] ?? pinnedAtOpen(match);
    },
    toggle(match: CommandMatch) {
      const key = pinKey(match);
      const pinned = !pins.has(match);
      changes[key] = pinned;
      if (pinned) storage.set(key, '1');
      else storage.remove(key);
    },
  };

  const groups = $derived.by(() => {
    const matches = matcher(query);
    return devices
      .map((device) => ({
        device,
        matches: deviceCommands(device)
          .filter(({ command }) => matches(command.name))
          .sort((a, b) => Number(pinnedAtOpen(b)) - Number(pinnedAtOpen(a))),
      }))
      .filter((group) => group.matches.length > 0);
  });
  const count = $derived(groups.reduce((sum, group) => sum + group.matches.length, 0));
</script>

<div class="all-commands">
  <TextField type="search" label={t('remote.search_commands')} bind:value={query} />
  <!-- Said as the search narrows the list, for a screen reader that stays in the field. -->
  <p class="count" role="status">{t('counts.commands', { count })}</p>
  {#each groups as { device, matches }, index (device.id)}
    <section>
      <SectionLabel label={device.name} id={`${uid}-device-${index}`} level={3} />
      <CommandList {pins} {matches} labelledby={`${uid}-device-${index}`} {sender} />
    </section>
  {:else}
    <EmptyState message={t('devices.no_command_match', { query: query.trim() })}>
      {#snippet icon()}<Icon paths={searchPaths} />{/snippet}
    </EmptyState>
  {/each}
</div>

<style>
  .all-commands {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .count {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }
</style>
