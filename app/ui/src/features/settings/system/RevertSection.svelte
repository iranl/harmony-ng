<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { HubError, type HubHttpClient } from '../../../lib/services/http';
  import { FACTORY_RESET_WORD, revertToStock } from '../../../lib/services/system';

  /**
   * Back to the stock Logitech firmware (docs/UI_INVENTORY.md 16.24): what is lost, then the word
   * to type, then the progress until the Hub restarts on the stock firmware and stops answering.
   * The Linux 6.18 system goes back over SSH only: the row says so instead.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    /** The Hub runs the stock kernel; null until the system info is read. */
    available: boolean | null;
  }

  let { http, available }: Props = $props();

  let step = $state<'closed' | 'warn' | 'confirm' | 'running'>('closed');
  let word = $state('');
  let error = $state('');

  const wordTyped = $derived(word.trim().toUpperCase() === FACTORY_RESET_WORD);

  function close(): void {
    step = 'closed';
    word = '';
  }

  async function run(): Promise<void> {
    if (!wordTyped) return;
    step = 'running';
    error = '';
    try {
      await revertToStock(http);
    } catch (failure) {
      // The Hub restarting at once can cut the answer: only its own refusal is an error.
      if (
        failure instanceof HubError &&
        (failure.kind === 'http' || failure.kind === 'unauthorized')
      ) {
        error = failure.message;
        close();
      }
    }
  }
</script>

<SectionLabel label={t('revert.title')} id="revert-label" />
<ListGroup labelledby="revert-label">
  <ListRow
    title={t('revert.row')}
    subtitle={available === false ? t('revert.unavailable') : error || t('revert.row_hint')}
  >
    {#snippet trailing()}
      <Button size="small" variant="power" disabled={!available} onclick={() => (step = 'warn')}>
        {t('revert.start')}
      </Button>
    {/snippet}
  </ListRow>
</ListGroup>

<Dialog
  open={step === 'warn'}
  destructive
  title={t('revert.warn_title')}
  message={t('revert.warn_message')}
  confirmLabel={t('revert.continue')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => (step = 'confirm')}
  oncancel={close}
/>

<Dialog
  open={step === 'confirm'}
  destructive
  title={t('revert.confirm_title', { word: FACTORY_RESET_WORD })}
  message={t('revert.confirm_message', { word: FACTORY_RESET_WORD })}
  confirmLabel={t('revert.confirm')}
  confirmDisabled={!wordTyped}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void run()}
  oncancel={close}
>
  <TextField
    label={t('revert.word', { word: FACTORY_RESET_WORD })}
    autocomplete="off"
    bind:value={word}
  />
</Dialog>

<Dialog
  open={step === 'running'}
  variant="alert"
  title={t('revert.running_title')}
  message={t('revert.running_message')}
  confirmLabel={t('actions.close')}
  onconfirm={close}
  oncancel={close}
>
  <Progress label={t('revert.running_title')} />
</Dialog>
