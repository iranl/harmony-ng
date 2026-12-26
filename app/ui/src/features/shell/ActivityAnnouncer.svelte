<script lang="ts">
  import Announcer from '../../lib/components/Announcer.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { ActivityControl } from '../../lib/services/activity-control.svelte';
  import { activityName, nextLabel, transitionTitle } from '../remote/transition';

  /**
   * Tells a screen reader, over every screen, that an activity starts, runs or is off. The state
   * found on opening is not said, nor is the same state again after a short loss of the Hub.
   */
  type Shown = 'activities' | 'activityById' | 'currentId' | 'phase' | 'queued' | 'target';
  let { control }: { control: Pick<ActivityControl, Shown | 'transitioning'> } = $props();

  const current = $derived.by(() => {
    if (control.activities === null || control.phase === 'unknown') return null;
    if (control.transitioning) {
      const title = transitionTitle(control);
      return control.queued === null ? title : `${title} ${nextLabel(control, control.queued)}`;
    }
    if (control.phase === 'off') return t('remote.off_title');
    return `${activityName(control, control.currentId ?? '')} · ${t('remote.running')}`;
  });

  let known: string | null = null;
  let message = $state('');

  $effect(() => {
    if (current === null || current === known) return;
    if (known !== null) message = current;
    known = current;
  });
</script>

<Announcer {message} />
