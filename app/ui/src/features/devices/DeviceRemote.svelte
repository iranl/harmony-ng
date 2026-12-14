<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { remoteIcon } from '../../lib/icons/remote';
  import type { Device } from '../../lib/services/types';

  /**
   * The device page's Remote tab (docs/UI_DESIGN.md 7.5): the activity remote's keypad, with its
   * Keyboard and Keypad modes, scoped to this device and sending straight to it. That remote
   * engine comes with the Remote tab (plan lots 05 and 06) and plugs in here with `device`; until
   * then the tab points to the device's commands.
   */
  interface Props {
    device: Device;
    onshowcommands: () => void;
  }

  let { device, onshowcommands }: Props = $props();
</script>

<div data-device-id={device.id}>
  <EmptyState message={t('devices.remote_later')}>
    {#snippet icon()}<Icon paths={remoteIcon.regular} />{/snippet}
    {#snippet action()}
      <Button variant="tonal" onclick={onshowcommands}>{t('devices.show_commands')}</Button>
    {/snippet}
  </EmptyState>
</div>
