<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../../lib/components/segmented-tabs';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { keepSnackbarAbove } from '../../../lib/components/snackbar.svelte.js';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { fillPattern } from '../../../lib/router/match';
  import { getRouter } from '../../../lib/router/router.svelte';
  import type { ScreenProps } from '../../../lib/router/routes';
  import { appHubHttp, appInventory } from '../../../lib/services/app-hub';
  import { btHostState, sendBtKey, type BtHub } from '../../../lib/services/bluetooth';
  import {
    CommandsPartlySaved,
    isMacro,
    saveCommand,
    saveCommands,
    saveMacro,
    type CommandFields,
    type MacroDraft,
  } from '../../../lib/services/commands';
  import { sendDeviceCommand, sendIrCode } from '../../../lib/services/devices';
  import { commandForm, testPress } from '../command-form';
  import { HubError, type HubHttpClient } from '../../../lib/services/http';
  import {
    forgetRemoteLearned,
    learnIrCode,
    remoteLearnedCodes,
    testLearnedCode,
    type LearnedCode,
  } from '../../../lib/services/ir';
  import {
    appHarmonyArchive,
    type HarmonyArchive as Archive,
  } from '../../../lib/services/harmony-archive';
  import {
    appCommunityIr,
    type CommunityIr as Community,
  } from '../../../lib/services/community-ir';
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
  import { getPlugins, pluginCatalogue } from '../../../lib/services/plugins';
  import type { Device, DeviceCommand, NetConnectionSave } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { deviceHost } from '../../remote/bt-keys';
  import { useTopBar } from '../../shell/top-bar.svelte';
  import { choiceKey, type TransportChoice } from '../devices';
  import InventoryGate from '../InventoryGate.svelte';
  import RemoteLimitNotice from '../RemoteLimitNotice.svelte';
  import IrLearn from './IrLearn.svelte';
  import IrPaste from './IrPaste.svelte';
  import HarmonyArchive from './HarmonyArchive.svelte';
  import CommunityIr from './CommunityIr.svelte';
  import {
    catalogueFields,
    catalogueMacro,
    choicePlugin,
    creatableChoices,
    irViewOf,
    newCommandFields,
    type IrView,
  } from './add-command';
  import BtCustomCommand from './BtCustomCommand.svelte';
  import BtKeyCatalog from './BtKeyCatalog.svelte';
  import MqttCommand from './MqttCommand.svelte';
  import { mqttPulseMs } from './mqtt-topic';
  import { testSummary } from './net';
  import NetCommandEditor from './NetCommandEditor.svelte';
  import NetConnectionForm from './NetConnectionForm.svelte';
  import PluginCatalog from './PluginCatalog.svelte';
  import PluginCustomCommand from './PluginCustomCommand.svelte';

  /**
   * Adds commands to a device (docs/UI_DESIGN.md 7.5), at `/devices/<id>/commands/add/<transport>`
   * for administrators: the creators of the transport (a combined device's, picked here), each
   * with a test and a save; `/<view>` after it opens one of the infrared creators. A saved command
   * shows in the device's list once it is read again.
   */
  interface Props extends ScreenProps {
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow' | 'device'>;
    hub?: BtHub & Pick<HubStore, 'mqttStatus'> & Partial<Pick<HubStore, 'snapshot'>>;
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    /** Takes a saved code out of the remotes' inbox (DELETE). */
    inboxHttp?: Pick<HubHttpClient, 'delete'>;
    /** The Harmony IR archive, read on the Internet when asked. */
    archive?: Pick<Archive, 'manufacturers' | 'models' | 'device' | 'codeset'>;
    /** The community infrared databases, read on the Internet when asked. */
    community?: Pick<Community, 'files' | 'commands'>;
  }

  let {
    params,
    inventory = appInventory(),
    hub = getHub(),
    http = appHubHttp,
    inboxHttp = appHubHttp,
    archive = appHarmonyArchive(),
    community = appCommunityIr(),
  }: Props = $props();

  const PATH = '/devices/:id/commands/add/:transport';
  type BtView = 'keys' | 'custom';
  type PluginView = 'catalogue' | 'custom';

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

  let pluginView = $state<PluginView>('catalogue');
  let irView = $derived<IrView>(irViewOf(params['view']));

  /** The plugin's catalogue, read when its transport is shown: null while it is read. */
  interface Catalogue {
    readonly plugin: string;
    readonly commands: DeviceCommand[] | null;
    readonly error: string;
  }
  const plugin = $derived(
    device && choice?.transport === 'plugin' ? choicePlugin(device, choice) : '',
  );
  let catalogue = $state.raw<Catalogue | null>(null);
  let catalogueReads = 0;
  $effect(() => {
    const id = plugin;
    if (!id) return;
    const read = ++catalogueReads;
    untrack(() => {
      catalogue = { plugin: id, commands: null, error: '' };
      getPlugins(http).then(
        ({ plugins }) => {
          if (read !== catalogueReads) return;
          const definition = plugins.find((each) => each.id === id)?.device_definition;
          catalogue = { plugin: id, commands: pluginCatalogue(id, definition), error: '' };
        },
        (failure: unknown) => {
          if (read === catalogueReads)
            catalogue = { plugin: id, commands: [], error: errorMessage(failure) };
        },
      );
    });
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

  /**
   * Adds the commands (in pieces the Hub takes), then the sequences, one by one: the Hub refuses
   * one whose steps name a command the device does not have. Then reads the list again.
   */
  async function addAll(
    on: Device,
    to: TransportChoice,
    all: readonly CommandFields[],
    macros: readonly MacroDraft[] = [],
  ): Promise<string> {
    const fields = all.map((each) => newCommandFields(on, to, each));
    const count = await saveWithMacros(on, fields, macros).catch(async (failure: unknown) => {
      if (!(failure instanceof CommandsPartlySaved)) throw failure;
      // The pieces stored are on the Hub: the list shows them, the status line says what is not.
      await inventory.load();
      throw new CommandsPartlySaved(
        failure.stored,
        failure.cause,
        t('command_add.partly_added', {
          count: failure.stored,
          error: errorMessage(failure.cause),
        }),
      );
    });
    await inventory.load();
    return t('command_add.added_all', { count });
  }

  async function saveWithMacros(
    on: Device,
    fields: readonly CommandFields[],
    macros: readonly MacroDraft[],
  ): Promise<number> {
    let stored = fields.length > 0 ? await saveCommands(http, on.id, fields) : 0;
    for (const macro of macros) {
      try {
        await saveMacro(http, on.id, macro);
      } catch (failure) {
        if (stored === 0) throw failure;
        throw new CommandsPartlySaved(stored, failure);
      }
      stored += 1;
    }
    return stored;
  }

  /** Adds an entry of the plugin's catalogue: a command, or a sequence with its steps. */
  async function addCatalogued(
    on: Device,
    to: TransportChoice,
    command: DeviceCommand,
  ): Promise<string> {
    if (!isMacro(command)) return add(on, to, catalogueFields(command));
    await saveMacro(http, on.id, catalogueMacro(on, plugin, command));
    await inventory.load();
    return t('command_add.added_command', { command: command.name });
  }

  function addAllCatalogued(
    on: Device,
    to: TransportChoice,
    commands: readonly DeviceCommand[],
  ): Promise<string> {
    return addAll(
      on,
      to,
      commands.filter((each) => !isMacro(each)).map(catalogueFields),
      commands.filter(isMacro).map((each) => catalogueMacro(on, plugin, each)),
    );
  }

  /** Sends a saved plugin command, in its slot on a combined device. */
  async function sendPlugin(on: Device, to: TransportChoice, name: string): Promise<string> {
    const { transport, plugin: own } = to;
    const slot = on.type === 'Combined' ? { transport, ...(own && { plugin: own }) } : {};
    await sendDeviceCommand(http, on.id, { name, ...slot });
    return t('devices.sent', { command: name, device: on.name });
  }

  /** What a learn the Hub refused says (docs/API.md 5.2a). */
  const LEARN_FAILURES: Readonly<Partial<Record<number, MessageKey>>> = {
    408: 'command_add.learn_none',
    409: 'command_add.learn_busy',
    503: 'command_add.learn_no_receiver',
  };

  async function learnCode(): Promise<LearnedCode> {
    try {
      return await learnIrCode(http);
    } catch (failure) {
      const reason = failure instanceof HubError && LEARN_FAILURES[failure.status ?? 0];
      throw reason ? new Error(t(reason)) : failure;
    }
  }

  async function testLearned(on: Device, code: string): Promise<string> {
    await testLearnedCode(http, on.id, code);
    return t('commands.code_sent');
  }

  /** Sends a code once as the device's infrared commands go out: its port and repeats. */
  async function blast(on: Device, code: string): Promise<string> {
    await sendIrCode(
      http,
      code,
      testPress(on, commandForm({ name: '' }), hub.snapshot?.hub.ir_outputs ?? 3),
    );
    return t('commands.code_sent');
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
    <RemoteLimitNotice {device} />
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
      {#if choice.transport === 'ir'}
        <SegmentedTabs
          id="ir-add"
          wrap
          label={t('command_add.ir_views')}
          segments={[
            { id: 'learn', label: t('command_add.learn_tab') },
            { id: 'paste', label: t('command_add.paste_tab') },
            { id: 'archive', label: t('command_add.archive_tab') },
            { id: 'community', label: t('command_add.community_tab') },
          ]}
          selected={irView}
          onselect={(segment) => (irView = segment as IrView)}
          panelId={(id) => `ir-add-${id}`}
        />
        <!-- Both stay drawn, hidden in turn: a learned code or a pick survives a switch of tab,
             which no leave guard sees since the address stays. -->
        <div
          class="panel"
          role="tabpanel"
          id="ir-add-learn"
          aria-labelledby={segmentTabId('ir-add', 'learn')}
          hidden={irView !== 'learn'}
        >
          <IrLearn
            {device}
            {choice}
            learn={learnCode}
            test={(code) => testLearned(device, code)}
            add={(fields) => add(device, choice, fields)}
            remoteCodes={() => remoteLearnedCodes(http)}
            forgetRemote={(id) => forgetRemoteLearned(inboxHttp, id)}
          />
        </div>
        <div
          class="panel"
          role="tabpanel"
          id="ir-add-paste"
          aria-labelledby={segmentTabId('ir-add', 'paste')}
          hidden={irView !== 'paste'}
        >
          <IrPaste
            {device}
            {choice}
            test={(code) => blast(device, code)}
            add={(fields) => add(device, choice, fields)}
            addAll={(all) => addAll(device, choice, all)}
          />
        </div>
        <div
          class="panel"
          role="tabpanel"
          id="ir-add-archive"
          aria-labelledby={segmentTabId('ir-add', 'archive')}
          hidden={irView !== 'archive'}
        >
          <HarmonyArchive
            {device}
            {choice}
            {archive}
            test={(code) => blast(device, code)}
            addAll={(all) => addAll(device, choice, all)}
          />
        </div>
        <div
          class="panel"
          role="tabpanel"
          id="ir-add-community"
          aria-labelledby={segmentTabId('ir-add', 'community')}
          hidden={irView !== 'community'}
        >
          <CommunityIr
            {device}
            {choice}
            {community}
            test={(code) => blast(device, code)}
            addAll={(all) => addAll(device, choice, all)}
          />
        </div>
      {:else if choice.transport === 'bt'}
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
            {hub}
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
      {:else if choice.transport === 'plugin'}
        <SegmentedTabs
          id="plugin-add"
          label={t('command_add.plugin_views')}
          segments={[
            { id: 'catalogue', label: t('command_add.plugin_catalogue') },
            { id: 'custom', label: t('command_add.bt_custom') },
          ]}
          selected={pluginView}
          onselect={(segment) => (pluginView = segment as PluginView)}
          panelId={(id) => `plugin-add-${id}`}
        />
        <!-- Both stay drawn, hidden in turn, as the other creators' tabs. -->
        <div
          class="panel"
          role="tabpanel"
          id="plugin-add-custom"
          aria-labelledby={segmentTabId('plugin-add', 'custom')}
          hidden={pluginView !== 'custom'}
        >
          <PluginCustomCommand
            {device}
            {choice}
            {plugin}
            add={(fields) => add(device, choice, fields)}
            test={(name) => sendPlugin(device, choice, name)}
          />
        </div>
        <div
          class="panel"
          role="tabpanel"
          id="plugin-add-catalogue"
          aria-labelledby={segmentTabId('plugin-add', 'catalogue')}
          hidden={pluginView !== 'catalogue'}
        >
          {#if catalogue?.plugin !== plugin || catalogue.commands === null}
            <p class="loading" role="status">{t('app.loading')}</p>
          {:else if catalogue.error}
            <EmptyState message={t('command_add.plugin_load_failed', { error: catalogue.error })} />
          {:else}
            <PluginCatalog
              {device}
              {choice}
              {plugin}
              commands={catalogue.commands}
              add={(command) => addCatalogued(device, choice, command)}
              addAll={(commands) => addAllCatalogued(device, choice, commands)}
            />
          {/if}
        </div>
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
    <!-- In reach under any list: several commands are added in a row, then this leaves. -->
    <div class="bar" {@attach keepSnackbarAbove()}>
      <Button
        variant="outlined"
        onclick={() => router.back(fillPattern('/devices/:id/commands', { id: device.id }))}
      >
        {t('actions.done')}
      </Button>
    </div>
  </div>
{/snippet}

<style>
  .loading {
    margin: 0;
    color: var(--text-variant);
  }

  .page,
  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .bar {
    position: sticky;
    /* Above the shell's bottom bar, which a medium window keeps on a sub-page. */
    bottom: var(--shell-bottom-inset, 0px);
    z-index: 1;
    display: flex;
    justify-content: flex-end;
    padding: var(--space-3) 0;
    border-top: 1px solid var(--divider);
    background: var(--canvas);
  }

  .panel[hidden] {
    display: none;
  }
</style>
