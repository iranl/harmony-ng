<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { remoteIcon } from '../../lib/icons/remote';
  import type { RfStatus } from '../../lib/services/types';
  import { buttonsPath, remoteToEdit } from '../settings/remotes/remote-page';

  /** Opens the page of the Harmony remotes (docs/UI_DESIGN.md 7.6); nothing while none is paired. */
  interface Props {
    status: RfStatus | null | undefined;
    /** The activity it opens on; Off when none runs. */
    activityId?: string;
    /** An icon with a tooltip, for a row of them. */
    iconOnly?: boolean;
  }

  let { status, activityId, iconOnly = false }: Props = $props();

  const remote = $derived(remoteToEdit(status));
  const href = $derived(remote ? `#${buttonsPath(remote.slot, activityId)}` : undefined);
</script>

{#if href && iconOnly}
  <IconButton aria-label={t('remotes.edit')} title={t('remotes.edit')} {href}>
    {#snippet icon()}<Icon paths={remoteIcon.regular} />{/snippet}
  </IconButton>
{:else if href}
  <!-- Its own box: a column would stretch it. -->
  <div>
    <Button variant="outlined" size="small" {href}>
      <Icon paths={remoteIcon.regular} size={20} />{t('remotes.edit')}
    </Button>
  </div>
{/if}
