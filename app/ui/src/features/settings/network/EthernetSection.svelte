<script lang="ts">
  import Dialog from '../../../lib/components/Dialog.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { untrack } from 'svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { saveEthernet } from '../../../lib/services/network';
  import { rebootHub } from '../../../lib/services/system';
  import type { EthernetConfig } from '../../../lib/services/types';
  import ApplyActions from './ApplyActions.svelte';
  import {
    ethernetDirty,
    ethernetErrors,
    ethernetForm,
    ethernetRequest,
    hubAddresses,
    type ApplyMode,
    type MoveNotice,
  } from './network-form';
  import WayBack from './WayBack.svelte';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * Ethernet and IP settings (docs/UI_INVENTORY.md 13.03 to 13.05): DHCP or a static address,
   * which the Hub uses on Wi-Fi too, Wi-Fi setup over USB and the USB Wi-Fi adapter. Applying or
   * restarting first says where the Hub will be, since a new address ends this page's connection.
   * The page renders it again for each read of the stored settings, which resets the form.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    config: EthernetConfig | undefined;
    /** A USB Wi-Fi adapter is the Hub's Wi-Fi now. */
    adapterInUse: boolean;
    hubId: string | undefined;
    mdns: boolean;
    /** After a save: the page reads the network again and says where the Hub went. */
    /** Reads the network again; the save counts as running until the forms show what it stored. */
    onsaved: (notice?: MoveNotice) => Promise<void>;
  }

  let { http, config, adapterInUse, hubId, mdns, onsaved }: Props = $props();

  const saved = untrack(() => ethernetForm(config));
  let form = $state({ ...saved });

  let running = $state<ApplyMode | null>(null);
  let confirming = $state<'apply' | 'reboot' | null>(null);

  const errors = $derived(ethernetErrors(form));
  const firstError = $derived(Object.values(errors)[0]);
  const dirty = $derived(ethernetDirty(form, saved));
  guardUnsavedChanges(() => dirty, { saving: () => running !== null });

  // A static address is the Hub's next one; DHCP leaves only its mDNS name to go by.
  const addresses = $derived(
    hubAddresses({ ip: form.mode === 'static' ? form.ip.trim() : undefined, hubId, mdns }),
  );

  const modeOptions = $derived([
    { value: 'dhcp', label: t('network.dhcp') },
    { value: 'static', label: t('network.static'), description: t('network.static_hint') },
  ]);

  function request(mode: ApplyMode): void {
    if (mode === 'save') void save('save');
    else confirming = mode;
  }

  /** What the page says after a save: a new fixed address is tried first (docs/API.md 8.3). */
  function notice(mode: ApplyMode, trialSeconds?: number): string | undefined {
    if (trialSeconds) {
      const key = mode === 'save' ? 'network.notice_trial_next_start' : 'network.notice_trial';
      return t(key, { count: Math.ceil(trialSeconds / 60) });
    }
    if (mode === 'save') return undefined;
    return t(mode === 'apply' ? 'network.notice_applied' : 'network.notice_restarting');
  }

  async function save(mode: ApplyMode): Promise<void> {
    confirming = null;
    running = mode;
    try {
      // The Hub's Ethernet save never restarts it: a restart is its own request after the save.
      const answer = await saveEthernet(http, ethernetRequest(form, mode === 'apply'));
      if (mode === 'reboot') await rebootHub(http);
      // The adapter switch turned on starts its driver install, which matters more than the save.
      appSnackbar().show(
        t(
          answer.package_install
            ? 'network.adapter_installing'
            : mode === 'save'
              ? 'network.ethernet_saved'
              : mode === 'apply'
                ? 'network.ethernet_applied'
                : 'network.restarting',
        ),
      );
      const message = notice(mode, answer.trial_seconds);
      await onsaved(message ? { message, addresses } : undefined);
    } catch (error) {
      appSnackbar().show(t('network.save_failed', { error: errorMessage(error) }));
    } finally {
      running = null;
    }
  }
</script>

<!-- Its own box, so the sticky Save bar stays with this form and does not cover the next one. -->
<div class="form">
  <SectionLabel label={t('network.ethernet_settings')} id="ethernet-label" />
  <RadioGroup
    label={t('network.address_mode')}
    options={modeOptions}
    bind:value={() => form.mode, (mode) => (form.mode = mode === 'static' ? 'static' : 'dhcp')}
  />
  {#if form.mode === 'static'}
    <div class="fields">
      <TextField
        label={t('network.static_ip')}
        autocomplete="off"
        placeholder="192.168.1.50"
        error={errors.ip && t(errors.ip)}
        bind:value={form.ip}
      />
      <TextField
        label={t('network.netmask')}
        autocomplete="off"
        placeholder="255.255.255.0"
        error={errors.netmask && t(errors.netmask)}
        bind:value={form.netmask}
      />
      <TextField
        label={t('network.gateway')}
        autocomplete="off"
        placeholder="192.168.1.1"
        error={errors.gateway && t(errors.gateway)}
        bind:value={form.gateway}
      />
      <TextField
        label={t('network.dns')}
        hint={t('network.dns_hint')}
        autocomplete="off"
        placeholder="1.1.1.1"
        error={errors.dns && t(errors.dns)}
        bind:value={form.dns}
      />
    </div>
  {/if}

  <div class="switches">
    {#if form.usbWifiSetup !== null}
      <SwitchRow
        label={t('network.usb_setup')}
        description={t('network.usb_setup_hint')}
        bind:checked={() => form.usbWifiSetup ?? true, (on) => (form.usbWifiSetup = on)}
      />
    {/if}
    {#if form.usbWifiAdapter !== null}
      <SwitchRow
        label={t('network.usb_adapter')}
        description={adapterInUse
          ? t('network.usb_adapter_in_use')
          : saved.usbWifiAdapter
            ? t('network.usb_adapter_not_found')
            : t('network.usb_adapter_hint')}
        bind:checked={() => form.usbWifiAdapter ?? false, (on) => (form.usbWifiAdapter = on)}
      />
    {/if}
  </div>

  <ApplyActions
    context="ethernet-label"
    {dirty}
    {running}
    problem={firstError && t(firstError)}
    onsave={(mode) => request(mode)}
  />
</div>

<Dialog
  open={confirming !== null}
  destructive={confirming === 'reboot'}
  title={t(confirming === 'reboot' ? 'network.reboot_confirm' : 'network.apply_confirm')}
  message={t(form.mode === 'static' ? 'network.moves_to_static' : 'network.moves_to_dhcp')}
  confirmLabel={t(confirming === 'reboot' ? 'network.save_reboot' : 'network.save_apply')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void save(confirming ?? 'apply')}
  oncancel={() => (confirming = null)}
>
  <WayBack {addresses} />
</Dialog>

<style>
  /* The label inside no longer follows the previous section, which spaces section labels. */
  .form {
    margin-top: var(--space-6);
  }

  .fields {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    margin-top: var(--space-4);
  }

  .switches {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    margin-top: var(--space-4);
  }
</style>
