<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconTile from '../../lib/components/IconTile.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { Activity, ActivityStateCode } from '../../lib/services/types';
  import { activityIconPaths } from '../../lib/icons/item-icons';

  /**
   * What the Hub is doing (docs/UI_DESIGN.md 7.4, docs/UI_INVENTORY.md 6.01): the running
   * activity with Open remote and Turn off, the one starting or stopping, or everything off.
   */
  interface Props {
    /** The running (or starting) activity; null when everything is off. */
    activity: Activity | null;
    state: ActivityStateCode;
    devices: string[];
    /** The name of the activity queued behind the running transition. */
    queued: string | null;
    busy: boolean;
    onopenremote: () => void;
    onturnoff: () => void;
  }

  let { activity, state, devices, queued, busy, onopenremote, onturnoff }: Props = $props();

  const overline = $derived(
    state === 1 ? t('activities.starting') : state === 3 ? t('activities.stopping') : null,
  );
  const iconPaths = $derived(activity ? activityIconPaths(activity) : []);
</script>

<section class="card" class:running={activity !== null} aria-labelledby="current-activity">
  {#if overline || activity}
    <p class="overline">{overline ?? t('activities.running_now')}</p>
  {/if}
  {#if activity}
    <div class="head">
      <IconTile active>
        {#snippet icon()}<Icon paths={iconPaths} />{/snippet}
      </IconTile>
      <div class="text">
        <h2 id="current-activity" class="name">{activity.name}</h2>
        {#if devices.length > 0}<p class="detail">{devices.join(', ')}</p>{/if}
      </div>
    </div>
    <div class="actions">
      <Button onclick={onopenremote}>{t('nav.open_remote')}</Button>
      <Button variant="power" disabled={busy || state === 3} onclick={onturnoff}>
        {t('terms.turn_off')}
      </Button>
    </div>
  {:else}
    <h2 id="current-activity" class="name">{t('activities.everything_off')}</h2>
    <p class="detail">{t('activities.everything_off_detail')}</p>
  {/if}
  {#if queued}<p class="detail">{t('activities.next', { name: queued })}</p>{/if}
</section>

<style>
  .card {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    padding: var(--space-5);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .card.running {
    background: var(--running);
  }

  .overline {
    margin: 0;
    font-size: var(--size-overline);
    font-weight: 600;
    letter-spacing: 0.04em;
    text-transform: uppercase;
    color: var(--primary);
  }

  .head {
    display: flex;
    align-items: center;
    gap: var(--space-4);
  }

  .text {
    min-width: 0;
  }

  .name {
    margin: 0;
    font-size: var(--size-card-title);
    font-weight: 600;
    line-height: 1.25;
    color: var(--text);
  }

  .detail {
    margin: 0;
    font-size: var(--size-subtitle);
    color: var(--text-variant);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-3);
  }
</style>
