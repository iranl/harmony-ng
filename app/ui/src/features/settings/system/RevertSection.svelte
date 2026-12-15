<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { FACTORY_RESET_WORD, revertToStock } from '../../../lib/services/system';
  import { errorMessage } from '../../../lib/util/errors';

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
  let sending = $state(false);

  const wordTyped = $derived(word.trim().toUpperCase() === FACTORY_RESET_WORD);

  function close(): void {
    step = 'closed';
    word = '';
  }

  async function run(): Promise<void> {
    if (!wordTyped || sending) return;
    sending = true;
    error = '';
    try {
      // The Hub answers before its script starts (docs/API.md 1.10): no answer is a failure.
      await revertToStock(http);
      step = 'running';
    } catch (failure) {
      error = errorMessage(failure);
      close();
      appSnackbar().show(t('revert.failed', { error }));
    } finally {
      sending = false;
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
  confirmDisabled={!wordTyped || sending}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void run()}
  oncancel={() => {
    // Sent: the Hub's answer decides what comes next.
    if (!sending) close();
  }}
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
