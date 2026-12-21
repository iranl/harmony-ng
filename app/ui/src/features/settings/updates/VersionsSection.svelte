<script lang="ts">
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubUpdateStatus, RfStatus } from '../../../lib/services/types';

  /** The versions of the Hub's parts and of its remotes (docs/UI_INVENTORY.md 16.17, 5.01). */
  interface Props {
    status: HubUpdateStatus | null;
    rf: Pick<RfStatus, 'slots'> | null;
  }

  let { status, rf }: Props = $props();

  const rows = $derived(
    [
      { title: t('versions.hub'), value: status?.current_version },
      { title: t('versions.app'), value: __APP_VERSION__ },
      { title: t('versions.commit'), value: status?.commit },
      { title: t('versions.built'), value: status?.build_time },
      { title: t('versions.firmware'), value: status?.fw_version },
      { title: t('versions.rf'), value: status?.rf_version },
      { title: t('versions.bluetooth'), value: status?.bt_version },
      // A remote that never reported its version says "unknown" or "N/A".
      ...(rf?.slots ?? [])
        .filter(
          (slot) => slot.active && slot.sw_version && !/^(unknown|N\/A)$/i.test(slot.sw_version),
        )
        .map((slot) => {
          const model = slot.model_name ?? slot.model;
          return {
            title: model
              ? t('versions.remote', { slot: slot.slot, model })
              : t('versions.remote_slot', { slot: slot.slot }),
            value: slot.sw_version,
          };
        }),
    ].filter((row): row is { title: string; value: string } => Boolean(row.value)),
  );
</script>

<SectionLabel label={t('versions.title')} id="versions-label" />
<ListGroup labelledby="versions-label">
  {#each rows as row (row.title)}
    <ListRow title={row.title} value={row.value} />
  {/each}
</ListGroup>
