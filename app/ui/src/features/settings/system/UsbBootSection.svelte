<script lang="ts">
  import { onMount } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getUsbBoot, usbBootAction } from '../../../lib/services/system';
  import type { UsbBootStatus } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { formatMegabytes } from './format';

  /**
   * Boot from a USB stick (docs/USB_BOOT.md): on a Hub running a system from the stick, the stick's
   * systems and the flash, and which one U-Boot-NG boots next. A Hub running from its flash, or one
   * without the route, shows nothing: reading the stick there takes the USB port to host mode.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
  }

  let { http }: Props = $props();

  let status = $state.raw<UsbBootStatus | null>(null);
  let failure = $state('');
  let acting = $state(false);

  async function load(): Promise<void> {
    try {
      status = await getUsbBoot(http);
      failure = '';
    } catch {
      // a Hub without the route, or one that cannot read the stick, shows nothing
      status = null;
    }
  }

  async function pick(action: { action: 'default'; system: string } | { action: 'off' }) {
    acting = true;
    try {
      status = await usbBootAction(http, action);
      failure = '';
    } catch (error) {
      failure = t('usb_boot.action_failed', { error: errorMessage(error) });
    }
    acting = false;
  }

  onMount(() => void load());
</script>

{#if status?.running}
  <SectionLabel label={t('usb_boot.title')} id="usb-boot-label" />
  {#if failure}<p class="error" role="alert">{failure}</p>{/if}
  <p class="note">{t('usb_boot.running', { name: status.running })}</p>
  <ListGroup labelledby="usb-boot-label">
    {#each status.systems as system (system.name)}
      <ListRow title={system.name} subtitle={formatMegabytes(system.size_kb)}>
        {#snippet trailing()}
          {#if status!.default === system.name}
            <span class="next">{t('usb_boot.boots_next')}</span>
          {:else}
            <Button
              size="small"
              variant="tonal"
              disabled={acting}
              onclick={() => void pick({ action: 'default', system: system.name })}
            >
              {t('usb_boot.boot_next')}
            </Button>
          {/if}
        {/snippet}
      </ListRow>
    {/each}
    <ListRow title={t('usb_boot.flash')} subtitle={t('usb_boot.flash_note')}>
      {#snippet trailing()}
        {#if status!.default === ''}
          <span class="next">{t('usb_boot.boots_next')}</span>
        {:else}
          <Button
            size="small"
            variant="tonal"
            disabled={acting}
            onclick={() => void pick({ action: 'off' })}
          >
            {t('usb_boot.use_flash')}
          </Button>
        {/if}
      {/snippet}
    </ListRow>
  </ListGroup>
  <p class="note">{t('usb_boot.note')}</p>
{/if}

<style>
  .note,
  .error {
    margin: var(--space-2) 0 0;
    font-size: var(--size-label);
  }

  .note {
    color: var(--text-variant);
  }

  .error {
    margin: 0 0 var(--space-2);
    color: var(--error);
  }

  .next {
    font-size: var(--size-label);
    color: var(--text-variant);
  }
</style>
