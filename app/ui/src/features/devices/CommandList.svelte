<script lang="ts">
  import pinIcon from '@phosphor-icons/core/assets/regular/push-pin.svg?raw';
  import pinnedIcon from '@phosphor-icons/core/assets/fill/push-pin-fill.svg?raw';
  import sendIcon from '@phosphor-icons/core/assets/regular/paper-plane-tilt.svg?raw';
  import editIcon from '@phosphor-icons/core/assets/regular/pencil-simple.svg?raw';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { BadgeProps } from '../../lib/components/Badge.svelte';
  import type { CommandSender } from './command-sender.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { Device, DeviceCommand } from '../../lib/services/types';
  import {
    commandBadge,
    commandDetails,
    commandKey,
    commandTitle,
    haDetails,
    holdClassOf,
    irAlternative,
    isLockedCommand,
    unsentReason,
    type CommandMatch,
  } from './devices';

  // Commands a tap sends at once, from the device page or from a search of the Devices tab.
  interface Props {
    matches: readonly CommandMatch[];
    /** Local pin state and toggle for each command. When both are set, onedit takes precedence. */
    pins?: { has: (match: CommandMatch) => boolean; toggle: (match: CommandMatch) => void };
    /** The id of the section label that names the list. */
    labelledby: string;
    /** Under each command, the device it goes to: a search lists several devices' commands. */
    showDevice?: boolean;
    sender: Pick<CommandSender, 'send'>;
    /** The Hub is out of reach: the commands stay visible but cannot be sent. */
    disabled?: boolean;
    /** An edit button beside each command, for administrators. */
    onedit?: (command: DeviceCommand) => void;
    /**
     * Every device of the Hub, to find the Home Assistant command a Combined device's `ha`
     * command points at: its label and its control (docs/API.md 3.10, 12.2).
     */
    devices?: readonly Device[];
  }

  let {
    matches,
    pins,
    labelledby,
    showDevice = false,
    sender,
    disabled = false,
    onedit,
    devices = [],
  }: Props = $props();

  /**
   * The pills after the transport's: a command the Hub keeps for a Bluetooth link, and an infrared
   * alternative, lit while it is in use.
   */
  function extraBadges(device: Device, command: DeviceCommand): BadgeProps[] {
    const ir = irAlternative(device, command);
    const hc = holdClassOf(command);
    return [
      ...(hc === 'repeatable'
        ? [{ label: t('hold_ui.badge_repeats'), active: true }]
        : hc === 'fire_once'
          ? [{ label: t('hold_ui.badge_once') }]
          : []),
      ...(isLockedCommand(device, command) ? [{ label: t('commands.locked_badge') }] : []),
      ...(ir ? [{ label: t('devices.transport_ir'), active: ir.on }] : []),
    ];
  }

  const pinPaths = phosphorPaths(pinIcon);
  const pinnedPaths = phosphorPaths(pinnedIcon);
  const sendPaths = phosphorPaths(sendIcon);
  const editPaths = phosphorPaths(editIcon);
</script>

<ListGroup {labelledby}>
  {#each matches as match (commandKey(match))}
    {@const { device, command } = match}
    <!-- A slider, a select or a control this app does not know is shown and not sent (12.4). -->
    <ListRow
      title={commandTitle(device, command, devices)}
      subtitle={[
        ...(showDevice ? [device.name] : []),
        ...commandDetails(device, command),
        ...haDetails(device, command, devices),
      ].join(' · ') || undefined}
      badge={commandBadge(device, command)}
      badges={extraBadges(device, command)}
      disabled={disabled || unsentReason(device, command, devices) !== null}
      onclick={() =>
        void sender.send(device, command, { title: commandTitle(device, command, devices) })}
      trailing={onedit ? editButton : pins ? pinButton : undefined}
    >
      {#snippet leading()}<span class="send"><Icon paths={sendPaths} size={20} /></span>{/snippet}
    </ListRow>
    {#snippet pinButton()}
      {#snippet glyph()}<Icon
          paths={pins?.has(match) ? pinnedPaths : pinPaths}
          size={20}
        />{/snippet}
      <IconButton
        variant="ghost"
        aria-pressed={pins?.has(match)}
        aria-label={t('remote.pin_command', { command: command.name })}
        icon={glyph}
        onclick={() => pins?.toggle(match)}
      />
    {/snippet}
    {#snippet editButton()}
      <IconButton
        variant="ghost"
        aria-label={t('devices.edit_command', { command: command.name })}
        icon={editGlyph}
        onclick={() => onedit?.(command)}
      />
    {/snippet}
  {/each}
</ListGroup>

{#snippet editGlyph()}<Icon paths={editPaths} size={20} />{/snippet}

<style>
  .send {
    display: inline-flex;
    color: var(--text-variant);
  }
</style>
