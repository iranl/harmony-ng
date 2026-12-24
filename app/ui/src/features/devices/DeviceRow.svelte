<script lang="ts">
  import eyeSlashIcon from '@phosphor-icons/core/assets/regular/eye-slash.svg?raw';
  import type { Snippet } from 'svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import ItemIcon from '../../lib/components/ItemIcon.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { deviceIconPaths } from '../../lib/icons/item-icons';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { fillPattern } from '../../lib/router/match';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import type { Device } from '../../lib/services/types';
  import { deviceSubtitle, shownState, transportBadge } from './devices';

  /** A device in a list of the Devices tab (docs/UI_DESIGN.md 7.5): the row opens its page. */
  interface Props {
    device: Device;
    hub: Pick<HubStore, 'connection' | 'deviceStates'>;
    /** The row's own buttons, before its chevron. */
    trailing?: Snippet;
  }

  let { device, hub, trailing }: Props = $props();

  const eyeSlashPaths = phosphorPaths(eyeSlashIcon);
</script>

<ListRow
  title={device.name}
  subtitle={deviceSubtitle(device, shownState(hub, device.id))}
  badge={transportBadge(device)}
  badges={device.hideOnRemote === true
    ? [{ label: t('devices.hidden_on_remote'), icon: eyeSlashPaths }]
    : []}
  href={`#${fillPattern('/devices/:id', { id: device.id })}`}
  chevron
  {trailing}
>
  {#snippet leading()}
    <IconTile>
      {#snippet icon()}<ItemIcon icon={device.icon} paths={deviceIconPaths(device)} />{/snippet}
    </IconTile>
  {/snippet}
</ListRow>
