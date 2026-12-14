<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { parsePin } from './bt-model';

  /**
   * The code a legacy PIN host shows while it pairs (docs/API.md 6.2a, docs/UI_INVENTORY.md 8.04
   * and 18.07). The Hub holds the host's request for 25 s; closing the sheet cancels it.
   */
  interface Props {
    open: boolean;
    /** The host that asks. */
    name: string;
    onsend: (pin: string) => void;
    oncancel: () => void;
  }

  let { open, name, onsend, oncancel }: Props = $props();

  let code = $state('');
  let error = $state<string>();

  // Each request starts with an empty field.
  $effect(() => {
    if (!open) {
      code = '';
      error = undefined;
    }
  });

  function send(event: SubmitEvent): void {
    event.preventDefault();
    const pin = parsePin(code);
    if (pin) onsend(pin);
    else error = t('bt.pin_invalid');
  }
</script>

<Sheet {open} title={t('bt.pin_title')} closeLabel={t('actions.cancel')} onclose={oncancel}>
  <form class="pin" onsubmit={send}>
    <p>{t('bt.pin_waiting', { name })}</p>
    <TextField
      label={t('bt.pin_label')}
      bind:value={code}
      {error}
      inputmode="numeric"
      autocomplete="one-time-code"
      maxlength={40}
    />
    <div class="actions">
      <Button variant="text" onclick={oncancel}>{t('actions.cancel')}</Button>
      <Button type="submit">{t('bt.pin_send')}</Button>
    </div>
  </form>
</Sheet>

<style>
  .pin {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .pin p {
    margin: 0;
    line-height: 1.5;
  }

  .actions {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
  }
</style>
