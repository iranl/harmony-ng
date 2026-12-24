<script lang="ts">
  import type { HubHttpClient } from '../../lib/services/http';
  import { layoutKey } from '../../lib/services/remote-layouts';
  import type { Device } from '../../lib/services/types';
  import RemoteControls from '../remote/RemoteControls.svelte';
  import { expandedWindow } from '../remote/wide-window.svelte';
  import type { CommandSender } from './command-sender.svelte';

  /**
   * The device page's Remote tab (docs/UI_DESIGN.md 7.5, UI_INVENTORY 4.01 and 4.03): the
   * activity remote's engine scoped to this device, sending straight to it, outside any activity.
   * Its keys, its number pad and every command in More keys, and its Keyboard and Touchpad when
   * it is a Bluetooth device; its on-screen buttons are those of its own saved layout.
   */
  interface Props {
    device: Device;
    http: Pick<HubHttpClient, 'get'>;
    sender: CommandSender;
    wide?: { readonly current: boolean };
  }

  let { device, http, sender, wide = expandedWindow() }: Props = $props();

  const devices = $derived([device]);
</script>

<RemoteControls
  {devices}
  buttonDevices={devices}
  layoutKey={layoutKey('device', device.id)}
  {http}
  {sender}
  {wide}
/>
