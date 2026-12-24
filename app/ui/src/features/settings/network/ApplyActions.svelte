<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import SaveBar from '../../../lib/components/SaveBar.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { ApplyMode } from './network-form';

  /**
   * The Save bar of a network form, with its three saves: applied now (the main one), stored for
   * the next start, or applied by a restart.
   */
  interface Props {
    /** The id of the form's title: the page has two of these bars. */
    context: string;
    dirty: boolean;
    /** The action of the form that runs, if one does. */
    running: string | null;
    problem?: string;
    /** Save without applying is off: the form holds a change only an applying save takes. */
    storeOff?: boolean;
    onsave: (mode: ApplyMode) => void;
  }

  let { context, dirty, running, problem, storeOff = false, onsave }: Props = $props();
</script>

<SaveBar
  label={t('network.save_apply')}
  {context}
  {dirty}
  {problem}
  saving={running === 'apply'}
  locked={running !== null && running !== 'apply'}
  onsave={() => onsave('apply')}
>
  {#snippet secondary(off)}
    <Button
      {context}
      variant="outlined"
      disabled={off}
      loading={running === 'reboot'}
      onclick={() => onsave('reboot')}
    >
      {t('network.save_reboot')}
    </Button>
    <Button
      {context}
      variant="tonal"
      disabled={off || storeOff}
      loading={running === 'save'}
      onclick={() => onsave('save')}
    >
      {t('actions.save')}
    </Button>
  {/snippet}
</SaveBar>
