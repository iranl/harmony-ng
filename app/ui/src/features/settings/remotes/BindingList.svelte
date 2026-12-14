<script lang="ts">
  import Badge from '../../../lib/components/Badge.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Activity, RemoteKeyBinding } from '../../../lib/services/types';
  import { summarizeBinding } from './button-map';

  /** One group of bindings (the keys, the screen buttons, the favourites), each opening its editor. */
  interface Props {
    label: string;
    rows: { title: string; binding: RemoteKeyBinding | undefined }[];
    activities: Activity[];
    /** Marks a binding with a long or double press. */
    markMultiPress?: boolean;
    onedit: (index: number) => void;
  }

  let { label, rows, activities, markMultiPress = false, onedit }: Props = $props();
</script>

<section class="bindings">
  <SectionLabel {label} />
  <ListGroup {label}>
    {#each rows as row, index (index)}
      <ListRow
        title={row.title}
        subtitle={summarizeBinding(row.binding, activities)}
        chevron
        onclick={() => onedit(index)}
      >
        {#snippet trailing()}
          {#if markMultiPress && (row.binding?.longPress || row.binding?.doublePress)}
            <Badge label={t('remotes.multi_badge')} />
          {/if}
        {/snippet}
      </ListRow>
    {/each}
  </ListGroup>
</section>

<style>
  .bindings {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }
</style>
