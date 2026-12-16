<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import { appSnackbar } from '../../lib/components/snackbar.svelte.js';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import {
    BT_TEXT_MAX_BYTES,
    btHostState,
    btTextRefused,
    sendBtText,
    untypeableChars,
    type BtHub,
  } from '../../lib/services/bluetooth';
  import type { Device } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';
  import { deviceHost } from './bt-keys';

  /**
   * Types a text on the device's host (UI_INVENTORY 3.17, 9.06): Send empties the box once the Hub
   * took the text, Clear empties it without sending. `hub_btstack` drops a text for a host that is
   * not connected or has no keyboard page, and skips the characters it has no key for, all without
   * a word: the box keeps the text then, and names those characters before anything is sent.
   */
  interface Props {
    device: Device;
    ws: BtHub;
  }

  let { device, ws }: Props = $props();

  let text = $state('');
  let sending = $state(false);
  let status = $state('');

  const tooLong = $derived(new TextEncoder().encode(text).length > BT_TEXT_MAX_BYTES);
  const skipped = $derived(untypeableChars(text));
  const error = $derived(
    tooLong
      ? t('bt_input.text_too_long', { max: BT_TEXT_MAX_BYTES })
      : skipped.length > 0
        ? t('bt_input.text_untypeable', { chars: skipped.join(' ') })
        : undefined,
  );

  function clear(): void {
    text = '';
    status = '';
  }

  async function send(event: SubmitEvent): Promise<void> {
    event.preventDefault();
    if (!text || error || sending) return;
    const host = deviceHost(device);
    if (btHostState(ws.btStatus, host) === 'disconnected') {
      status = t('bt_input.text_not_connected', { device: device.name });
      return;
    }
    const refused = btTextRefused(ws.btStatus, host, text);
    if (refused) {
      const why = refused === 'ps3' ? 'bt_input.text_ps3' : 'bt_input.text_no_keyboard';
      status = t(why, { device: device.name });
      return;
    }
    const sent = text;
    sending = true;
    status = '';
    try {
      await sendBtText(ws, sent, deviceHost(device));
      // A text typed while this one was on its way stays.
      if (text === sent) text = '';
      status = t('bt_input.text_sent', { device: device.name });
    } catch (error) {
      appSnackbar().show(t('bt_input.text_failed', { error: errorMessage(error) }));
    } finally {
      sending = false;
    }
  }
</script>

<form class="text" onsubmit={send}>
  <TextField
    label={t('bt_input.text_label')}
    bind:value={text}
    autocomplete="off"
    autocapitalize="off"
    spellcheck="false"
    hint={t('bt_input.text_hint')}
    {error}
  />
  <div class="actions">
    <p class="status" role="status">{status}</p>
    <Button variant="text" disabled={!text} onclick={clear}>
      {t('bt_input.clear')}
    </Button>
    <Button type="submit" disabled={!text || !!error} loading={sending}>
      {t('bt_input.send_text')}
    </Button>
  </div>
</form>

<style>
  .text {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .actions {
    display: flex;
    align-items: center;
    gap: var(--space-2);
  }

  .status {
    flex: 1;
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }
</style>
