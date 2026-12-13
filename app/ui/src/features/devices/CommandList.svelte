<script lang="ts">
  import sendIcon from '@phosphor-icons/core/assets/regular/paper-plane-tilt.svg?raw';
  import Icon from '../../lib/components/Icon.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { CommandSender } from './command-sender.svelte';
  import { commandBadge, commandKey, type CommandMatch } from './devices';

  // Commands a tap sends at once, from the device page or from a search of the Devices tab, and
  // the status line that says what went out.
  interface Props {
    matches: readonly CommandMatch[];
    /** The id of the section label that names the list. */
    labelledby: string;
    /** Under each command, the device it goes to: a search lists several devices' commands. */
    showDevice?: boolean;
    sender: Pick<CommandSender, 'send' | 'status'>;
    /** The Hub is out of reach: the commands stay visible but cannot be sent. */
    disabled?: boolean;
  }

  let { matches, labelledby, showDevice = false, sender, disabled = false }: Props = $props();

  const sendPaths = phosphorPaths(sendIcon);
</script>

<ListGroup {labelledby}>
  {#each matches as match (commandKey(match))}
    {@const { device, command } = match}
    <ListRow
      title={command.name}
      subtitle={showDevice ? device.name : undefined}
      badge={commandBadge(device, command)}
      {disabled}
      onclick={() => void sender.send(device, command)}
    >
      {#snippet leading()}<span class="send"><Icon paths={sendPaths} size={20} /></span>{/snippet}
    </ListRow>
  {/each}
</ListGroup>
<p class="status" role="status">{sender.status}</p>

<style>
  .status {
    min-height: 1.5em;
    margin: var(--space-2) 0 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .send {
    display: inline-flex;
    color: var(--text-variant);
  }
</style>
