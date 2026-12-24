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
    /** The row's menu, before its chevron. */
    menu?: Snippet;
  }

  let { device, hub, menu }: Props = $props();

  const href = $derived(`#${fillPattern('/devices/:id', { id: device.id })}`);
  const eyeSlashPaths = phosphorPaths(eyeSlashIcon);
</script>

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
      {#snippet icon()}<ItemIcon icon={device.icon} paths={deviceIconPaths(device)} />{/snippet}
    </IconTile>
  {/snippet}
  {#snippet trailing()}
    {@render menu?.()}
    <!-- The row's own link is the accessible path: this is its mouse affordance, drawn as
         ListRow draws a chevron, in a padded target (9 px alone is easy to miss). ListRow
         keeps its chevron decoration-only beside a trailing control, so the row draws
         its own here, hidden from assistive technology and out of the tab order. -->
    <a class="row-chevron" {href} aria-hidden="true" tabindex="-1"></a>
  {/snippet}
</ListRow>

<style>
  /* The row chevron of the device rows: ListRow's arrow, in line with it, in a target a mouse can hit. */
  .row-chevron {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    flex: 0 0 auto;
    margin-right: -6px;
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
