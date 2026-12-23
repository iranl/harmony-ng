<script lang="ts">
  import { onMount, untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField, { type SelectGroup } from '../../../lib/components/SelectField.svelte';
  import { showFailure, type SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import {
    cancelBtPin,
    connectBtHost,
    disconnectBtHost,
    getBtAdapters,
    getBtStatus,
    linkBtDevice,
    sendBtPin,
    startBtPairing,
    stopBtPairing,
    type BluetoothHttp,
  } from '../../../lib/services/bluetooth';
  import { commandOf } from '../../../lib/services/devices';
  import type { HubStore } from '../../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import type {
    BtAdaptersInfo,
    BtPairingRequest,
    BtStatus,
    Device,
  } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import {
    hasAddress,
    hostConnected,
    hostState,
    sameAddress,
  } from '../../settings/bluetooth/bt-model';
  import {
    adapterName,
    defaultDeviceAdapter,
    isAdaptersInfo,
  } from '../../settings/bluetooth/bt-adapters';
  import BtPairingForm from '../../settings/bluetooth/BtPairingForm.svelte';
  import BtPinPrompt from '../../settings/bluetooth/BtPinPrompt.svelte';
  import BtCalibrationSheet from './BtCalibrationSheet.svelte';
  import { BT_DELAY_S, BT_DURATION_S, type DeviceForm } from './device-form';

  /**
   * The Bluetooth host of the device (docs/UI_INVENTORY.md 7.2.10, 7.2.11, 7.2.13, 7.2.16): its
   * state, Connect, Disconnect, unlink, link a known host or pair a new one, which act at once;
   * and the reconnect settings, saved with the page.
   */
  interface Props {
    device: Device;
    devices: readonly Device[];
    form: DeviceForm;
    http: BluetoothHttp;
    hub: Pick<HubStore, 'btStatus'>;
    inventory: Pick<InventoryStore, 'load'>;
    snackbar: Pick<SnackbarService, 'show'>;
  }

  let { device, devices, form = $bindable(), http, hub, inventory, snackbar }: Props = $props();

  const HID_CODES =
    'https://github.com/Harmony-NG/harmony-ng/blob/main/docs/BLUETOOTH_HID_CODES.md';

  let read = $state.raw<BtStatus | null>(null);
  let reads = 0;
  let linkTo = $state('');
  let unlinking = $state(false);
  let calibrating = $state(false);
  /** The Hub's Bluetooth adapters: the picker shows with more than one (docs/API.md 6.10). */
  let adapters = $state.raw<BtAdaptersInfo | null>(null);
  const adapterOptions = $derived.by(() => {
    if (!adapters?.multi) return [];
    const fallback = defaultDeviceAdapter(adapters);
    return [
      {
        value: '',
        label: t('bt_adapters.device_adapter_default', {
          name: fallback ? adapterName(fallback) : 'default',
        }),
      },
      ...adapters.adapters.map((each) => ({ value: each.id, label: adapterName(each) })),
    ];
  });

  // A pushed status is newer than the one read when the page opened.
  const status = $derived(hub.btStatus ?? read);
  const addr = $derived(device.bdaddr ?? device.btHost ?? '');
  const linked = $derived(hasAddress(addr));
  const host = $derived(status?.hosts.find((each) => sameAddress(each.addr, addr)));
  const connected = $derived(hostConnected(status, addr));
  const others = $derived((status?.hosts ?? []).filter((each) => !sameAddress(each.addr, addr)));
  const hostLine = $derived(
    linked
      ? [addr, t(`bt.state_${host ? hostState(host) : 'no_key'}`)].join(' · ')
      : t('device_settings.bt_no_host'),
  );

  /**
   * Every command of every device, as `<deviceId>:<command>`: the trigger names a command, so a
   * combined device's name on two transports is offered once. Each names its device too, since a
   * closed select shows the option alone.
   */
  const triggers = $derived<SelectGroup[]>(
    devices
      .filter((each) => each.commands.length > 0)
      .map((each) => ({
        label: each.name,
        options: [...new Set(each.commands.map((command) => commandOf(command).name))].map(
          (name) => ({ value: `${each.id}:${name}`, label: `${each.name} · ${name}` }),
        ),
      })),
  );

  /**
   * The stored trigger when the list does not offer it, shown until another is picked: a command
   * of any device (stored without one), or of a device the Hub no longer has. The Hub reads the
   * device before the first colon, by id or by name (hw_action.c).
   */
  const storedTrigger = $derived.by(() => {
    const value = form.btTrigger;
    const offered = triggers.some((group) => group.options.some((each) => each.value === value));
    if (!value || offered) return [];
    const split = value.indexOf(':');
    const command = value.slice(split + 1);
    const owner = value.slice(0, Math.max(split, 0));
    const named = devices.find(
      (each) => each.id === owner || each.name.toLowerCase() === owner.toLowerCase(),
    );
    const label = !owner
      ? t('device_settings.bt_trigger_any_device', { command })
      : `${named?.name ?? t('activity_editor.deleted_device')} · ${command}`;
    return [{ value, label }];
  });

  async function refresh(): Promise<void> {
    const run = ++reads;
    const next = await getBtStatus(http).catch(() => null);
    if (run === reads && next) read = next;
  }

  /** Runs one Bluetooth call, says what it did, then reads what it changed. */
  async function act(call: () => Promise<unknown>, done?: string, relinked = false): Promise<void> {
    try {
      await call();
      if (done) snackbar.show(done);
    } catch (error) {
      showFailure(snackbar, t('bt.failed', { error: errorMessage(error) }));
    }
    // A link is stored in devices.json, which the page shows.
    await Promise.all([refresh(), relinked ? inventory.load() : undefined]);
  }

  const hostName = $derived(host?.name || addr);

  function pair(request: BtPairingRequest): void {
    void act(
      () => startBtPairing(http, request),
      request.profile === 'ps3'
        ? undefined
        : t('bt.pairing_started', { name: request.name, device: device.name }),
    );
  }

  function link(): void {
    const target = linkTo;
    linkTo = '';
    void act(
      () => linkBtDevice(http, device.id, target),
      t('bt.linked', { device: device.name, name: target }),
      true,
    );
  }

  function unlink(): void {
    unlinking = false;
    void act(
      () => linkBtDevice(http, device.id, ''),
      t('bt.unlinked', { device: device.name, name: hostName }),
      true,
    );
  }

  function applyDelay(delay: number, trigger: string): void {
    form.btReconnectDelaySec = delay;
    form.btTrigger = trigger;
    calibrating = false;
    snackbar.show(t('device_settings.calibrate_applied', { delay }));
  }

  onMount(() =>
    untrack(() => {
      void refresh();
      getBtAdapters(http).then(
        (info) => {
          if (isAdaptersInfo(info)) adapters = info;
        },
        () => undefined, // an older Hub: one adapter
      );
    }),
  );
</script>

<section aria-labelledby="ds-bt">
  <SectionLabel label={t('device_settings.bluetooth')} id="ds-bt" />
  <BtPinPrompt
    pin={status?.pin}
    onsend={(code) => void act(() => sendBtPin(http, code), t('bt.pin_sent'))}
    oncancel={() => void act(() => cancelBtPin(http))}
  />
  <ListGroup labelledby="ds-bt">
    <ListRow title={linked ? hostName : t('device_settings.bt_host')} subtitle={hostLine}>
      {#snippet trailing()}
        {#if linked}
          <div class="row-actions">
            {#if connected}
              <Button
                size="small"
                variant="outlined"
                onclick={() =>
                  void act(
                    () => disconnectBtHost(http, addr),
                    t('bt.disconnected', { name: hostName }),
                  )}
              >
                {t('bt.disconnect')}
              </Button>
            {:else}
              <Button
                size="small"
                variant="tonal"
                disabled={host?.paired === false}
                onclick={() =>
                  void act(() => connectBtHost(http, addr), t('bt.connecting', { name: hostName }))}
              >
                {t('bt.connect')}
              </Button>
            {/if}
            <Button size="small" variant="text" onclick={() => (unlinking = true)}>
              {t('device_settings.bt_unlink')}
            </Button>
          </div>
        {/if}
      {/snippet}
    </ListRow>
  </ListGroup>

  {#if others.length > 0}
    <div class="link">
      <SelectField
        label={t('device_settings.bt_link_known')}
        options={[
          { value: '', label: t('device_settings.bt_pick_host') },
          ...others.map((each) => ({ value: each.addr, label: each.name || each.addr })),
        ]}
        bind:value={linkTo}
      />
      <div>
        <Button variant="tonal" disabled={!linkTo} onclick={link}>
          {t('device_settings.bt_link')}
        </Button>
      </div>
    </div>
  {/if}

  <SectionLabel label={t('device_settings.bt_pair')} id="ds-bt-pair" level={3} />
  <BtPairingForm
    labelledby="ds-bt-pair"
    {device}
    pairing={status?.pairing === true}
    disabled={status?.running !== true}
    onstart={pair}
    onstop={() => void act(() => stopBtPairing(http), t('bt.pairing_stopped'))}
  />
  <p class="help">{t('device_settings.bt_pair_help')}</p>

  <SectionLabel label={t('device_settings.bt_reconnect')} id="ds-bt-reconnect" level={3} />
  <ListGroup labelledby="ds-bt-reconnect">
    <li>
      <SwitchRow
        label={t('device_settings.bt_auto_reconnect')}
        description={t('device_settings.bt_auto_reconnect_detail')}
        bind:checked={form.btAutoReconnect}
      />
    </li>
    {#if form.btAutoReconnect}
      <li class="field">
        <SelectField
          label={t('device_settings.bt_trigger')}
          hint={t('device_settings.bt_trigger_hint')}
          options={[
            { value: '', label: t('device_settings.bt_trigger_any') },
            ...storedTrigger,
            ...triggers,
          ]}
          bind:value={form.btTrigger}
        />
      </li>
      <li class="field">
        <Stepper
          label={t('device_settings.bt_delay')}
          hint={t('device_settings.bt_delay_hint')}
          decrementLabel={t('device_settings.less')}
          incrementLabel={t('device_settings.more')}
          min={BT_DELAY_S.min}
          max={BT_DELAY_S.max}
          bind:value={form.btReconnectDelaySec}
        />
        <div class="inline">
          <Button
            size="small"
            variant="tonal"
            disabled={!linked}
            onclick={() => (calibrating = true)}
          >
            {t('device_settings.calibrate')}
          </Button>
        </div>
      </li>
      <li class="field">
        <Stepper
          label={t('device_settings.bt_duration')}
          decrementLabel={t('device_settings.less')}
          incrementLabel={t('device_settings.more')}
          min={BT_DURATION_S.min}
          max={BT_DURATION_S.max}
          bind:value={form.btReconnectDurationSec}
        />
      </li>
    {/if}
    <ListRow
      title={t('device_settings.hid_codes')}
      subtitle={t('device_settings.hid_codes_detail')}
      href={HID_CODES}
      external
    />
  </ListGroup>

  <SectionLabel label={t('device_settings.bt_identity')} id="ds-bt-identity" level={3} />
  <ListGroup labelledby="ds-bt-identity">
    {#if adapterOptions.length}
      <li class="field">
        <SelectField
          label={t('bt_adapters.device_adapter')}
          options={adapterOptions}
          hint={t('bt_adapters.device_adapter_hint')}
          bind:value={form.btAdapter}
        />
      </li>
    {/if}
    <li class="field">
      <TextField
        label={t('device_settings.bt_name')}
        hint={t('device_settings.bt_name_hint')}
        placeholder="Harmony Keyboard"
        maxlength={63}
        bind:value={form.btName}
      />
    </li>
    <li class="field">
      <TextField
        label={t('device_settings.bt_vendor_id')}
        hint={t('device_settings.bt_id_hint')}
        placeholder="0x046D"
        code
        bind:value={form.btVendorId}
      />
    </li>
    <li class="field">
      <TextField
        label={t('device_settings.bt_product_id')}
        hint={t('device_settings.bt_id_hint')}
        placeholder="0xC52B"
        code
        bind:value={form.btProductId}
      />
    </li>
  </ListGroup>
  <p class="help">{t('device_settings.bt_identity_help')}</p>
</section>

<BtCalibrationSheet
  open={calibrating}
  {addr}
  {connected}
  {triggers}
  trigger={form.btTrigger}
  {devices}
  {http}
  ondisconnect={() => void act(() => disconnectBtHost(http, addr))}
  onapply={applyDelay}
  onclose={() => (calibrating = false)}
/>

<Dialog
  open={unlinking}
  destructive
  title={t('device_settings.bt_unlink_title', { name: hostName })}
  message={t('device_settings.bt_unlink_message', { device: device.name })}
  confirmLabel={t('device_settings.bt_unlink')}
  cancelLabel={t('actions.cancel')}
  onconfirm={unlink}
  oncancel={() => (unlinking = false)}
/>

<style>
  li {
    list-style: none;
  }

  li:not(:first-child) {
    border-top: 1px solid var(--divider);
  }

  .field {
    padding: var(--space-2) var(--space-4) var(--space-3);
  }

  .row-actions,
  .inline {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .inline {
    margin-top: var(--space-2);
  }

  .link {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    margin-top: var(--space-4);
  }

  .help {
    margin: var(--space-2) 0 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.5;
  }
</style>
