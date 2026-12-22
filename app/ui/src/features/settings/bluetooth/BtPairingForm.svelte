<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import {
    BT_PAGES,
    type BtPage,
    type BtPairingRequest,
    type BtProfile,
    type Device,
  } from '../../../lib/services/types';
  import { pairingTargets } from './bt-model';
  import BtPagesField from './BtPagesField.svelte';

  /**
   * Pairing mode (docs/UI_INVENTORY.md 8.03): the name the host sees, the device the host is for,
   * what the Hub pairs as and, for a keyboard, the pages the host gets.
   */
  interface Props {
    /** The devices to choose from, without `device`. */
    devices?: readonly Device[];
    /** Pairing mode is on. */
    pairing: boolean;
    disabled: boolean;
    /** The id of the section label that names the form. */
    labelledby: string;
    /** The device the new host is for, when the form is one device's: no device to choose then. */
    device?: Device;
    onstart: (request: BtPairingRequest) => void;
    onstop: () => void;
  }

  let { devices = [], pairing, disabled, labelledby, device, onstart, onstop }: Props = $props();

  // The name the stock firmware and the legacy UI give the Hub (docs/API.md 6.2); a device with a
  // Bluetooth name of its own (btName, docs/API.md 3.2) offers it as the pairing name.
  let name = $state(untrack(() => device?.btName?.trim() || 'Harmony Keyboard'));
  let chosen = $state('');
  const deviceId = $derived(device?.id ?? chosen);
  let profile = $state<BtProfile>('keyboard');
  let pages = $state<BtPage[]>([...BT_PAGES]);
  let tried = $state(false);

  const targets = $derived(pairingTargets(devices));
  const deviceOptions = $derived([
    { value: '', label: t('bt.pair_device_none') },
    ...[
      { label: t('bt.bluetooth_devices'), devices: targets.bluetooth },
      { label: t('bt.other_devices'), devices: targets.other },
    ]
      .filter((group) => group.devices.length)
      .map((group) => ({
        label: group.label,
        options: group.devices.map((each) => ({ value: each.id, label: each.name })),
      })),
  ]);
  const deviceError = $derived(tried && !deviceId ? t('bt.pair_device_required') : undefined);
  const shownName = $derived(name.trim() || 'Harmony Keyboard');

  function start(event: SubmitEvent): void {
    event.preventDefault();
    tried = true;
    if (!deviceId) return;
    onstart({
      name: shownName,
      deviceId,
      profile,
      ...(profile === 'keyboard' && { pages }),
    });
  }
</script>

{#if pairing}
  <div class="pairing">
    <p role="status">
      {profile === 'ps3' ? t('bt.pairing_on_ps3') : t('bt.pairing_on', { name: shownName })}
    </p>
    <Button variant="outlined" onclick={onstop}>{t('bt.stop_pairing')}</Button>
  </div>
{:else}
  <form class="form" aria-labelledby={labelledby} onsubmit={start}>
    {#if !device}
      <SelectField
        label={t('bt.pair_device')}
        options={deviceOptions}
        bind:value={chosen}
        error={deviceError}
        {disabled}
      />
    {/if}
    <RadioGroup
      label={t('bt.profile')}
      options={[
        { value: 'keyboard', label: t('bt.profile_keyboard') },
        { value: 'ps3', label: t('bt.profile_ps3') },
      ]}
      value={profile}
      {disabled}
      onchange={(value) => (profile = value as BtProfile)}
    />
    {#if profile === 'keyboard'}
      <TextField
        label={t('bt.pair_name')}
        hint={t('bt.pair_name_hint')}
        bind:value={name}
        maxlength={48}
        autocomplete="off"
        {disabled}
      />
      <BtPagesField
        {pages}
        {disabled}
        hint={t('bt.pages_hint')}
        onchange={(next) => (pages = next)}
      />
    {/if}
    <div>
      <Button type="submit" {disabled}>{t('bt.start_pairing')}</Button>
    </div>
  </form>
{/if}

<style>
  .form,
  .pairing {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .pairing {
    align-items: flex-start;
  }

  .pairing p {
    margin: 0;
    font-size: var(--size-body);
    line-height: 1.5;
  }
</style>
