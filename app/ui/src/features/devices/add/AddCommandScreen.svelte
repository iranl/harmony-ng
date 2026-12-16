<script lang="ts">
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../../lib/components/segmented-tabs';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { fillPattern } from '../../../lib/router/match';
  import { getRouter } from '../../../lib/router/router.svelte';
  import type { ScreenProps } from '../../../lib/router/routes';
  import { appHubHttp, appInventory } from '../../../lib/services/app-hub';
  import { btHostState, sendBtKey, type BtHub } from '../../../lib/services/bluetooth';
  import { saveCommand, type CommandFields } from '../../../lib/services/commands';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import { testMqttPulse } from '../../../lib/services/mqtt';
  import {
    forgetNetPin,
    saveNetConnection,
    testNet,
    type NetTestResult,
    type NetTransport,
  } from '../../../lib/services/net-devices';
  import type { Device, NetConnectionSave } from '../../../lib/services/types';
  import { deviceHost } from '../../remote/bt-keys';
  import { useTopBar } from '../../shell/top-bar.svelte';
  import { choiceKey, type TransportChoice } from '../devices';
  import InventoryGate from '../InventoryGate.svelte';
  import { creatableChoices, newCommandFields } from './add-command';
  import BtCustomCommand from './BtCustomCommand.svelte';
  import BtKeyCatalog from './BtKeyCatalog.svelte';
  import MqttCommand from './MqttCommand.svelte';
  import { mqttPulseMs } from './mqtt-topic';
  import { testSummary } from './net';
  import NetCommandEditor from './NetCommandEditor.svelte';
  import NetConnectionForm from './NetConnectionForm.svelte';

  /**
   * Adds commands to a device (docs/UI_DESIGN.md 7.5), at `/devices/<id>/commands/add/<transport>`
   * for administrators: the creators of the transport (a combined device's, picked here), each
   * with a test and a save. A saved command shows in the device's list once it is read again.
   */
  interface Props extends ScreenProps {
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow' | 'device'>;
    hub?: BtHub & Pick<HubStore, 'mqttStatus'>;
    http?: Pick<HubHttpClient, 'post'>;
  }

  let { params, inventory = appInventory(), hub = getHub(), http = appHubHttp }: Props = $props();

  const PATH = '/devices/:id/commands/add/:transport';
  type BtView = 'keys' | 'custom';

  const router = getRouter();
  // svelte-ignore state_referenced_locally
  inventory.follow();

  const device = $derived(inventory.device(params['id'] ?? ''));
  const choices = $derived(device ? creatableChoices(device) : []);
  const choice = $derived(choices.find((each) => choiceKey(each) === params['transport']));
  let btView = $state<BtView>('keys');
  // What the transport field shows: a pick until the screen follows it, and the transport the
  // screen is on again once "Keep editing" stays. The same select, so the focus comes back to it.
  let shownChoice = $derived(choice ? choiceKey(choice) : '');
  $effect(() => {
    if (!router.leavePending) shownChoice = choice ? choiceKey(choice) : '';
  });

  useTopBar(() => ({
    title: device ? t('command_add.title_device', { device: device.name }) : undefined,
  }));

  function pick(key: string): void {
    void router.navigate(fillPattern(PATH, { id: params['id'] ?? '', transport: key }), {
      replace: true,
    });
  }

  async function testBtKey(on: Device, code: string): Promise<string> {
    // The device's host, or the one it is linked to (legacy `sendBtKey`); else the one connected.
    // The ack only says the key reached hub_btstack: the pushed status says whether the host has it.
    const host = deviceHost(on);
    const state = btHostState(hub.btStatus, host);
    await sendBtKey(hub, code, 'tap', host);
    if (state === 'connected') return t('command_add.key_sent');
    return t(state === 'disconnected' ? 'command_add.key_host_off' : 'command_add.key_handed');
  }

  async function testMqtt(on: Device, name: string): Promise<string> {
    const topic = await testMqttPulse(http, {
      deviceId: on.id,
      device: on.name || on.id,
      command: name,
      pulseMs: mqttPulseMs(on),
    });
    return t('command_add.published', { topic });
  }

  /** A combined device names the connection a call is about (3.10); another has one. */
  const connectionOf = (on: Device, transport: NetTransport) =>
    on.type === 'Combined' ? transport : undefined;

  async function saveConnection(
    on: Device,
    transport: NetTransport,
    connection: NetConnectionSave,
  ): Promise<string> {
    await saveNetConnection(http, on.id, connection, connectionOf(on, transport));
    await inventory.load();
    return t('command_add.net_saved');
  }

  /** A run's summary for the status line: what a failed one said is the request's error. */
  function summary(result: NetTestResult): string {
    const said = testSummary(result);
    if (!result.ok) throw new Error(said);
    return said;
  }

  async function testConnection(on: Device, transport: NetTransport): Promise<string> {
    const combined = connectionOf(on, transport);
    return summary(await testNet(http, on.id, combined ? { transport: combined } : {}));
  }

  async function forgetPin(on: Device, transport: NetTransport): Promise<string> {
    const removed = await forgetNetPin(http, on.id, connectionOf(on, transport));
    return t(removed ? 'command_add.net_pin_forgotten' : 'command_add.net_no_pin');
  }

  async function runCommand(on: Device, name: string): Promise<string> {
    return summary(await testNet(http, on.id, { command: name }));
  }

  /** Saves the command, then reads the list again, so the creators see it among the device's. */
  async function add(on: Device, to: TransportChoice, fields: CommandFields): Promise<string> {
    const saved = newCommandFields(on, to, fields);
    await saveCommand(http, on.id, saved);
    await inventory.load();
    return t('command_add.added_command', { command: saved.name });
  }
</script>

<InventoryGate {inventory}>
  {#if !device}
    <EmptyState message={t('devices.not_found')} />
  {:else if !choice}
    <EmptyState message={t('command_add.none')} />
  {:else}
    {@render creators(device, choice)}
  {/if}
</InventoryGate>

{#snippet creators(device: Device, choice: TransportChoice)}
  <div class="page">
    {#if choices.length > 1}
      <SelectField
        label={t('commands.transport_filter')}
        options={choices.map((each) => ({ value: choiceKey(each), label: each.label }))}
        bind:value={shownChoice}
        onchange={pick}
      />
    {/if}
    <!-- A creator belongs to one device and transport: another starts it afresh. -->
    {#key `${device.id}/${choiceKey(choice)}`}
      {#if choice.transport === 'bt'}
        <SegmentedTabs
          id="bt-add"
          label={t('command_add.bt_views')}
          segments={[
            { id: 'keys', label: t('command_add.bt_keys') },
            { id: 'custom', label: t('command_add.bt_custom') },
          ]}
          selected={btView}
          onselect={(segment) => (btView = segment as BtView)}
          panelId={(id) => `bt-add-${id}`}
        />
        <!-- Both stay drawn, hidden in turn: a filter or a command being typed survives a switch
             of tab, which no leave guard sees since the address stays. -->
        <div
          class="panel"
          role="tabpanel"
          id="bt-add-keys"
          aria-labelledby={segmentTabId('bt-add', 'keys')}
          hidden={btView !== 'keys'}
        >
          <BtKeyCatalog
            {device}
            {choice}
            test={(code) => testBtKey(device, code)}
            add={(fields) => add(device, choice, fields)}
          />
        </div>
        <div
          class="panel"
          role="tabpanel"
          id="bt-add-custom"
          aria-labelledby={segmentTabId('bt-add', 'custom')}
          hidden={btView !== 'custom'}
        >
          <BtCustomCommand
            {device}
            {choice}
            test={(code) => testBtKey(device, code)}
            add={(fields) => add(device, choice, fields)}
          />
        </div>
      {:else if choice.transport === 'http' || choice.transport === 'tcp'}
        {@const transport = choice.transport}
        <NetConnectionForm
          {device}
          {transport}
          save={(connection) => saveConnection(device, transport, connection)}
          test={() => testConnection(device, transport)}
          forget={() => forgetPin(device, transport)}
        />
        <NetCommandEditor
          {device}
          {choice}
          {transport}
          add={(fields) => add(device, choice, fields)}
          test={(name) => runCommand(device, name)}
        />
      {:else}
        <MqttCommand
          {device}
          {choice}
          baseTopic={hub.mqttStatus?.baseTopic || null}
          test={(name) => testMqtt(device, name)}
          add={(fields) => add(device, choice, fields)}
        />
      {/if}
    {/key}
  </div>
{/snippet}

<style>
  .page,
  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .panel[hidden] {
    display: none;
  }
</style>
