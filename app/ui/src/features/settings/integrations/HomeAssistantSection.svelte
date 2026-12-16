<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { requestRediscovery } from '../../../lib/services/mqtt';
  import HubSettingSwitch from '../HubSettingSwitch.svelte';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * Home Assistant (docs/UI_INVENTORY.md 16.05, 16.22): the discovery entities published again on
   * request, and the Logitech-compatible mode for Home Assistant's core `harmony` integration.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    baseTopic: string;
    /** The broker is connected and the Hub publishes discovery entities. */
    canRediscover: boolean;
  }

  let { http, baseTopic, canRediscover }: Props = $props();

  let sending = $state(false);

  async function rediscover(): Promise<void> {
    sending = true;
    try {
      await requestRediscovery(http, baseTopic);
      appSnackbar().show(t('ha.rediscover_sent'));
    } catch (error) {
      appSnackbar().show(t('ha.rediscover_failed', { error: errorMessage(error) }));
    } finally {
      sending = false;
    }
  }
</script>

<SectionLabel label={t('ha.title')} id="ha-label" />
<ListGroup labelledby="ha-label">
  <ListRow
    title={t('ha.rediscover')}
    subtitle={t(canRediscover ? 'ha.rediscover_hint' : 'ha.rediscover_unavailable')}
  >
    {#snippet trailing()}
      <Button
        size="small"
        variant="tonal"
        disabled={!canRediscover}
        loading={sending}
        onclick={() => void rediscover()}
      >
        {t('ha.rediscover_action')}
      </Button>
    {/snippet}
  </ListRow>
</ListGroup>

<HubSettingSwitch
  {http}
  setting="legacy_enabled"
  title={t('logitech.title')}
  label={t('logitech.label')}
  description={t('logitech.hint')}
  onMessage={t('logitech.on')}
  offMessage={t('logitech.off')}
  failedMessage={(error) => t('logitech.failed', { error })}
  loadFailedMessage={t('logitech.load_failed')}
/>
