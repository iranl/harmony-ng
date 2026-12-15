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
  // The hosts, once: then the pushed status keeps them current.
  // svelte-ignore state_referenced_locally
  getBtStatus(http).then(
    (status) => (read = status),
    () => undefined,
  );
  const status = $derived(hub.btStatus ?? read);
  const hosts = $derived((status?.hosts ?? []).filter((host) => hasAddress(host.addr)));

  let chosen = $state('');
  /** A host that is no longer listed falls back to the automatic choice. */
  const host = $derived(hosts.find((each) => sameAddress(each.addr, chosen)));
  /** What the keys are sent to: the host chosen, as the remote's components take a device. */
  const targetDevice = $derived<Device>({
    id: '',
    name: host ? host.name || host.addr : t('bt_tool.automatic'),
    type: 'BT',
    bdaddr: host?.addr,
    commands: [],
  });

  type Mode = 'keyboard' | 'touchpad';
  let mode = $state<Mode>('keyboard');
  let script = $state('');
  const canEdit = $derived(session.role !== 'user');
  const devices = $derived(inventory.devices ?? []);
  const reload = () => void inventory.load();
</script>

<div class="tool">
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
  <div role="tabpanel" id={`bt-tool-${mode}`} aria-labelledby={segmentTabId('bt-tool-mode', mode)}>
    <BtInput {mode} device={targetDevice} {sender} ws={hub} {storage}>
      {#snippet target()}
        <div class="picker">
          <SelectField
            label={t('bt_tool.host')}
            options={[
              { value: '', label: t('bt_tool.automatic') },
              ...hosts.map(({ addr, name, connected }) => ({
                value: addr,
                label: connected
                  ? t('bt_tool.host_connected', { host: name || addr })
                  : name || addr,
              })),
            ]}
            value={host?.addr ?? ''}
            onchange={(value) => (chosen = value)}
          />
        </div>
      {/snippet}
    </BtInput>
  </div>

  <BtMacroStudio
    bind:script
    ws={hub}
    {http}
    host={host?.addr}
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

  .picker {
    flex: 1 1 240px;
  }
</style>
