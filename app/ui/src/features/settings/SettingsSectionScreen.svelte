<script lang="ts">
  import { t } from '../../lib/i18n/index.svelte';
  import type { ScreenProps } from '../../lib/router/routes';
  import PlaceholderNote from '../shell/PlaceholderNote.svelte';
  import KernelPackagesPanel from './KernelPackagesPanel.svelte';

  let { params }: ScreenProps = $props();

  // The driver packages of the pages that use them (docs/UI_DESIGN.md 7.6): the USB Wi-Fi
  // adapter on Network, USB storage and both on System. The rest of each page comes later.
  const packages: Record<string, string[]> = {
    network: ['usb-wifi'],
    system: ['usb-storage', 'usb-wifi'],
  };
  const names = $derived(packages[params['section'] ?? ''] ?? []);
</script>

{#if names.length}
  <KernelPackagesPanel {names} />
{/if}
<PlaceholderNote text={t('screen.placeholder')} />
