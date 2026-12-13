<script lang="ts">
  import { t } from '../../lib/i18n/index.svelte';
  import type { ScreenProps } from '../../lib/router/routes';
  import PlaceholderNote from '../shell/PlaceholderNote.svelte';
  import DiscoverySwitch from './DiscoverySwitch.svelte';
  import KernelPackagesPanel from './KernelPackagesPanel.svelte';

  let { params }: ScreenProps = $props();

  // What the pages still to come already have (docs/UI_DESIGN.md 7.6): Network's mDNS switch and
  // its USB Wi-Fi adapter driver. The rest of each page comes later.
  const network = $derived(params['section'] === 'network');
</script>

{#if network}
  <DiscoverySwitch />
  <KernelPackagesPanel names={['usb-wifi']} />
{/if}
<PlaceholderNote text={t('screen.placeholder')} />
