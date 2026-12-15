<script lang="ts">
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import HubSettingSwitch from './HubSettingSwitch.svelte';

  /** mDNS discovery (docs/UI_INVENTORY.md 16.04, docs/API.md 1.11). */
  let { http }: { http?: Pick<HubHttpClient, 'get' | 'post'> } = $props();
</script>

<HubSettingSwitch
  {http}
  setting="mdns_enabled"
  title={t('discovery.title')}
  label={t('discovery.label')}
  description={t('discovery.hint')}
  onMessage={t('discovery.on')}
  offMessage={t('discovery.off')}
  failedMessage={(error) => t('discovery.failed', { error })}
  loadFailedMessage={t('discovery.load_failed')}
/>
