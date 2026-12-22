<script lang="ts">
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../../lib/components/segmented-tabs';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp, appInventory, appSession } from '../../../lib/services/app-hub';
  import { getBtStatus } from '../../../lib/services/bluetooth';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import type { SessionStore } from '../../../lib/services/session.svelte';
  import type { KeyValueStorage } from '../../../lib/services/storage';
  import type { BtStatus, Device } from '../../../lib/services/types';
  import BtInput from '../../remote/BtInput.svelte';
  import { hasAddress, sameAddress } from '../../settings/bluetooth/bt-model';
  import { CommandSender } from '../command-sender.svelte';
  import BtMacroStudio from './BtMacroStudio.svelte';
  import BtSavedMacros from './BtSavedMacros.svelte';

  /**
   * The Bluetooth keyboard tool (UI_INVENTORY 9.01 to 9.09; docs/UI_DESIGN.md 7.5, Tools): the
   * remote's keyboard and touchpad sent to a host picked here, the macro studio and the saved
   * macros. The host chosen here is this screen's alone: the remote keeps its activity's device.
   */
  interface Props {
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    hub?: Pick<HubStore, 'btStatus' | 'sendAction'>;
    inventory?: Pick<InventoryStore, 'devices' | 'load' | 'follow'>;
    session?: Pick<SessionStore, 'role'>;
    storage?: KeyValueStorage;
  }

  let {
    http = appHubHttp,
    hub = getHub(),
    inventory = appInventory(),
    session = appSession(),
    storage,
  }: Props = $props();

  // The screen follows the list it opened with: the shell never passes another one.
  // svelte-ignore state_referenced_locally
  inventory.follow();
  // svelte-ignore state_referenced_locally
  const sender = new CommandSender(http);

  let read = $state<BtStatus | null>(null);
  // The hosts, once: then the pushed status keeps them current. The `user` role may not read
  // the route (403); the snapshot's `bt_status` gives it the hosts.
  // svelte-ignore state_referenced_locally
  getBtStatus(http).then(
    (status) => (read = status),
    () => undefined,
  );
  const status = $derived(hub.btStatus ?? read);
  /** The paired hosts; `hosts` also lists hosts only named in the devices' links. */
  const hosts = $derived(
    (status?.hosts ?? []).filter((host) => host.paired !== false && hasAddress(host.addr)),
  );

  let chosen = $state('');
  /**
   * The host picked, else the one the Hub's keys go to when it is connected, else a connected
   * one, else the first. Every key names its host: one sent without would go to the host of the
   * Hub's last `TARGET`, whichever client sent it, not to "the connected host".
   */
  const host = $derived(
    hosts.find((each) => sameAddress(each.addr, chosen)) ??
      hosts.find((each) => each.connected && sameAddress(each.addr, status?.host?.addr ?? '')) ??
      hosts.find((each) => each.connected) ??
      hosts[0],
  );
  /**
   * What the keys are sent to: the host chosen, as the remote's components take a device. None
   * without a paired host: nothing is sent then, since a report without an address would go to
   * the host of the Hub's last `TARGET`.
   */
  const targetDevice = $derived<Device | null>(
    host
      ? { id: '', name: host.name || host.addr, type: 'BT', bdaddr: host.addr, commands: [] }
      : null,
  );

  type Mode = 'keyboard' | 'touchpad';
  let mode = $state<Mode>('keyboard');
  let script = $state('');
  const canEdit = $derived(session.role !== 'user');
  const devices = $derived(inventory.devices ?? []);
  const reload = () => void inventory.load();
</script>

<div class="tool">
  {#if !targetDevice}
    <p class="no-host" role="status">{t('bt_tool.no_host')}</p>
  {:else}
    <SegmentedTabs
      id="bt-tool-mode"
      label={t('remote.modes')}
      segments={[
        { id: 'keyboard', label: t('remote.mode_keyboard') },
        { id: 'touchpad', label: t('remote.mode_touchpad') },
      ]}
      selected={mode}
      onselect={(id) => (mode = id as Mode)}
      panelId={(id) => `bt-tool-${id}`}
    />
    <div
      role="tabpanel"
      id={`bt-tool-${mode}`}
      aria-labelledby={segmentTabId('bt-tool-mode', mode)}
    >
      <BtInput {mode} device={targetDevice} {sender} ws={hub} {storage}>
        {#snippet target()}
          <div class="picker">
            <SelectField
              label={t('bt_tool.host')}
              options={hosts.map(({ addr, name, connected }) => ({
                value: addr,
                label: connected
                  ? t('bt_tool.host_connected', { host: name || addr })
                  : name || addr,
              }))}
              value={host?.addr ?? ''}
              onchange={(value) => (chosen = value)}
            />
          </div>
        {/snippet}
      </BtInput>
    </div>
  {/if}

  <BtMacroStudio
    bind:script
    ws={hub}
    {http}
    target={targetDevice}
    {devices}
    canSave={canEdit}
    onsaved={reload}
  />

  <BtSavedMacros
    {devices}
    {http}
    canDelete={canEdit}
    onopen={(saved) => (script = saved)}
    ondeleted={reload}
  />
</div>

<style>
  .tool {
    display: flex;
    flex-direction: column;
    gap: var(--space-6);
  }

  .no-host {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .picker {
    flex: 1 1 240px;
  }
</style>
