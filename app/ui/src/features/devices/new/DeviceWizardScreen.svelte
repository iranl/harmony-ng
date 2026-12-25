<script lang="ts">
  import { onMount, untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import IconPicker from '../../../lib/components/IconPicker.svelte';
  import { appSnackbar, type SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import WizardFrame from '../../../lib/components/WizardFrame.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { fillPattern } from '../../../lib/router/match';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { ScreenProps } from '../../../lib/router/routes';
  import { appHubHttp, appInventory, appSession } from '../../../lib/services/app-hub';
  import {
    appTemplates,
    buildDeviceFromTemplate,
    setupValues,
    type DeviceTemplate,
    type TemplateCatalog,
    type TemplateEntry,
  } from '../../../lib/services/device-templates';
  import { createDevice, storedName, type NewDevice } from '../../../lib/services/devices';
  import { getHaBridge, type HaBridgeStatus } from '../../../lib/services/ha-bridge';
  import { HubError, type HubHttpClient } from '../../../lib/services/http';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import type { SessionStore } from '../../../lib/services/session.svelte';
  import type { Device, InstalledPlugin, MarketplacePlugin } from '../../../lib/services/types';
  import { isRecord } from '../../../lib/util/guards';
  import { errorMessage } from '../../../lib/util/errors';
  import { needsCommands } from '../add/add-command';
  import DetailsStep from './DetailsStep.svelte';
  import {
    choosePlugin,
    deviceRequest,
    draftChanged,
    draftErrors,
    dropRemovedPlugins,
    missingPlugin,
    newDeviceDraft,
    togglePlugin,
    type DeviceDraft,
    type DeviceKind,
  } from './draft';
  import { deviceIconChoices, drawDeviceIcon } from '../device-icons';
  import { PluginTypes } from './plugin-types.svelte';
  import { STEP_TITLES, wizardSteps, type StepId } from './steps';
  import {
    hasSetupErrors,
    openSetup,
    setupErrors,
    setupName,
    type TemplateSetup,
  } from './template-setup';
  import TemplateListStep from './TemplateListStep.svelte';
  import TemplateSetupStep from './TemplateSetupStep.svelte';
  import TypeStep from './TypeStep.svelte';

  /**
   * A new device (docs/UI_DESIGN.md 7.5 and 10.2, docs/UI_INVENTORY.md 7.1.01 to 7.1.05, 15.03):
   * a type, then its details and icon; or a template, then its setup. `/devices/new/plugin/:plugin`
   * opens on the plugin's type, from its card. The wizard closes once the Hub lists the device; one
   * without commands goes on to the Commands step, at its own address (CommandsStepScreen).
   */
  interface Props extends ScreenProps {
    http?: HubHttpClient;
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow'>;
    session?: Pick<SessionStore, 'status'>;
    snackbar?: SnackbarService;
    templates?: TemplateCatalog;
  }

  /** A save whose answer was lost: what was sent, the ids listed before it, and why. */
  interface LostSave {
    name: string;
    before: readonly string[];
    reason: string;
  }

  let {
    params,
    http = appHubHttp,
    inventory = appInventory(),
    session = appSession(),
    snackbar = appSnackbar(),
    templates = appTemplates(),
  }: Props = $props();

  const router = getRouter();
  // svelte-ignore state_referenced_locally
  const plugins = new PluginTypes(http);
  // svelte-ignore state_referenced_locally
  inventory.follow();

  let draft = $state<DeviceDraft>(newDeviceDraft());
  /** The draft as the wizard opened, to tell whether anything changed. */
  let initial = newDeviceDraft();
  let fromTemplate = $state(false);
  let entry = $state.raw<TemplateEntry | null>(null);
  let template = $state.raw<DeviceTemplate | null>(null);
  let setup = $state<TemplateSetup>({ name: '', defaultName: '', transports: [], typed: {} });
  let opening = $state<string | null>(null);
  let haBridge = $state.raw<HaBridgeStatus | null>(null);
  let current = $state(0);
  let reached = $state(0);
  let tried = $state(false);
  let saving = $state(false);
  let installing = $state.raw<MarketplacePlugin | null>(null);
  let failure = $state<string | null>(null);
  /** The install the user is asked to confirm, and how to answer it. */
  let asking = $state.raw<{ entry: MarketplacePlugin; answer: (yes: boolean) => void } | null>(
    null,
  );
  /**
   * The device the Hub answered for. From then on it exists: Create is never sent again, and
   * leaving asks nothing.
   */
  let stored = $state.raw<{ id: string; name: string } | null>(null);
  /** The save whose answer was lost, until the list shows whether it was stored. */
  let lost: LostSave | null = null;
  /** Counts the templates opened, so a slow download of an earlier one is dropped. */
  let openingRun = 0;
  /** Counts the addresses opened, so the plugin list read for an earlier one is dropped. */
  let address = 0;

  /**
   * The device as filled in so far; null before a type or a template is picked, and while a
   * template's default commands wait for the plugin that `finish` installs.
   */
  const request = $derived.by((): NewDevice | null => {
    if (!fromTemplate) return draft.kind && deviceRequest(draft, plugins.installed ?? []);
    if (!template) return null;
    const { id = '', default_commands: withDefaults } = template.transports.plugin ?? {};
    const plugin = plugins.find(id);
    if (setup.transports.includes('plugin') && withDefaults && !plugin) return null;
    return templateRequest(template, plugin);
  });
  const steps = $derived(
    wizardSteps(
      fromTemplate,
      request !== null && needsCommands({ ...request, id: '', commands: request.commands ?? [] }),
    ),
  );
  const step = $derived<StepId>(steps[current]);
  const canInstall = $derived(session.status !== 'open');
  const taken = $derived((inventory.devices ?? []).map((device) => device.name));
  const busy = $derived(saving || installing !== null);
  const changed = $derived(fromTemplate || draftChanged(draft, initial));

  // A new device goes to the remotes with the next Push: it waits until the device is created.
  guardUnsavedChanges(() => changed && stored === null, { holdsPush: true });

  onMount(() => {
    getHaBridge(http).then(
      (status) => (haBridge = status),
      () => undefined,
    );
  });

  // From a plugin's card: the plugin's type, its details next. The shell keeps this screen when
  // only the plugin changes, so each address opens afresh.
  $effect(() => {
    const pluginId = params.plugin;
    untrack(() => {
      const run = ++address;
      draft = newDeviceDraft();
      initial = newDeviceDraft();
      fromTemplate = false;
      template = entry = null;
      current = reached = 0;
      tried = false;
      failure = null;
      stored = lost = null;
      void plugins.load().then(() => {
        if (run !== address || pluginId === undefined) return;
        const plugin = plugins.find(pluginId);
        if (!plugin) {
          failure = t('device_new.plugin_missing', { id: pluginId });
          return;
        }
        choosePlugin(draft, plugin);
        initial = $state.snapshot(draft);
        open(1);
      });
    });
  });

  function open(index: number): void {
    current = index;
    reached = Math.max(reached, index);
  }

  /** Between a device of a type and one from a template, the steps after the type differ. */
  function useTemplate(on: boolean): void {
    if (fromTemplate !== on) reached = 0;
    fromTemplate = on;
  }

  function chooseKind(kind: Exclude<DeviceKind, 'plugin'>): void {
    useTemplate(false);
    draft.kind = kind;
    // Only a Combined device keeps plugins, those of its plugin transport.
    if (kind !== 'Combined') draft.plugins = [];
    open(1);
  }

  function choosePluginType(plugin: InstalledPlugin): void {
    useTemplate(false);
    choosePlugin(draft, plugin);
    open(1);
  }

  /** Asks before installing a plugin (docs/UI_INVENTORY.md 7.1.03); null when it was not. */
  async function install(offer: MarketplacePlugin): Promise<InstalledPlugin | null> {
    const name = offer.name ?? offer.id;
    if (!canInstall) {
      failure = t('plugins.sign_in_needed');
      return null;
    }
    const yes = await new Promise<boolean>((answer) => (asking = { entry: offer, answer }));
    asking = null;
    if (!yes) return null;
    installing = offer;
    failure = null;
    try {
      const plugin = await plugins.install(offer);
      snackbar.show(t('plugins.installed_done', { name }));
      return plugin;
    } catch (error) {
      failure = t('plugins.install_failed', { error: errorMessage(error) });
      return null;
    } finally {
      installing = null;
    }
  }

  /** The installed plugin, installed first from the repositories when it is not. */
  async function ensurePlugin(id: string): Promise<InstalledPlugin | null> {
    const found = plugins.find(id);
    if (found) return found;
    const offer = await plugins.offer(id);
    if (offer) return install(offer);
    failure = t('device_new.plugin_not_offered', { id });
    return null;
  }

  async function pickTemplate(picked: TemplateEntry): Promise<void> {
    const run = ++openingRun;
    opening = picked.id;
    failure = null;
    try {
      const loaded = await templates.template(picked);
      if (run !== openingRun) return;
      entry = picked;
      template = loaded;
      setup = openSetup(loaded, taken);
      tried = false;
      open(2);
    } catch (error) {
      if (run === openingRun) {
        failure = t('device_new.template_failed', { error: errorMessage(error) });
      }
    } finally {
      if (run === openingRun) opening = null;
    }
  }

  /** What the Hub said when it refused the device; its bare 400 says nothing, so say what to check. */
  function refusal(error: unknown): string {
    if (error instanceof HubError && error.status === 400) {
      const data = isRecord(error.data) ? error.data : {};
      if (!data.error && !data.message && !data.reply) return t('device_new.hub_refused');
    }
    return errorMessage(error);
  }

  /** Whether the Hub answered no; any other failure leaves the device perhaps stored. */
  const refused = (error: unknown) =>
    error instanceof HubError && (error.kind === 'http' || error.kind === 'unauthorized');

  /**
   * Creates the device, then opens it once the Hub lists it. After a lost answer the device may
   * exist: nothing is sent again until the list shows it is not there, as a second would be made.
   */
  async function create(device: NewDevice): Promise<void> {
    failure = null;
    if (lost && !(await absent(lost))) return;
    // The ids listed before the save tell the device sent from one made elsewhere meanwhile.
    if (!inventory.devices) await inventory.load();
    const before = inventory.devices?.map((listed) => listed.id);
    if (!before) {
      failure = t('device_new.create_failed', { reason: errorMessage(inventory.error) });
      return;
    }
    try {
      stored = { id: await createDevice(http, device), name: device.name };
    } catch (error) {
      if (refused(error)) {
        failure = t('device_new.create_failed', { reason: refusal(error) });
        return;
      }
      lost = { name: device.name, before, reason: errorMessage(error) };
      if (await absent(lost)) failure = t('device_new.create_unsure', { reason: lost.reason });
      return;
    }
    await openStored();
  }

  /**
   * Whether the list shows the device of a lost answer is not on the Hub: one under its name, as
   * the Hub stores it, and not listed before. When it is there it is opened; when the list cannot
   * be read it may be there.
   */
  async function absent(save: LostSave): Promise<boolean> {
    await inventory.load();
    if (inventory.error) {
      failure = t('device_new.create_unsure', { reason: save.reason });
      return false;
    }
    const name = storedName(save.name);
    const saved = inventory.devices?.find(
      (listed) => listed.name === name && !save.before.includes(listed.id),
    );
    if (!saved) return true;
    stored = { id: saved.id, name: saved.name };
    await openStored();
    return false;
  }

  /**
   * Reads the list again, the Hub being the only source of truth, and opens the new device, or its
   * Commands step when it has none. Either takes the wizard's place: Back never returns to it.
   */
  async function openStored(): Promise<void> {
    if (!stored) return;
    const { id, name } = stored;
    failure = null;
    let device: Device | undefined;
    try {
      // The store keeps a failed read's error rather than throwing it.
      await inventory.load();
      if (inventory.error) throw inventory.error;
      device = inventory.devices?.find((listed) => listed.id === id);
      if (!device) throw new Error(t('device_new.not_stored'));
    } catch (error) {
      failure = t('device_new.created_unlisted', { name, id, reason: errorMessage(error) });
      return;
    }
    snackbar.show(t('device_new.created', { name }));
    const path = needsCommands(device) ? '/devices/new/:start/commands/:id' : '/devices/:id';
    const start = fromTemplate ? 'template' : 'type';
    await router.navigate(fillPattern(path, { id, start }), { replace: true });
  }

  async function readAgain(): Promise<void> {
    if (saving) return;
    saving = true;
    try {
      await openStored();
    } finally {
      saving = false;
    }
  }

  function templateRequest(from: DeviceTemplate, plugin?: InstalledPlugin | null): NewDevice {
    return buildDeviceFromTemplate(
      from,
      setup.transports,
      setupValues(from, setup.typed),
      setupName(setup),
      plugin?.device_definition,
    );
  }

  async function finish(): Promise<void> {
    tried = true;
    if (saving || stored) return;
    saving = true;
    try {
      if (!fromTemplate) {
        const installed = plugins.installed ?? [];
        const missing = missingPlugin(draft, installed);
        // A field emptied after its step was left: back to it.
        if (Object.keys(draftErrors(draft)).length > 0) open(steps.indexOf('details'));
        else if (missing) {
          // Removed since it was chosen, from another window.
          failure = t('device_new.plugin_gone', { id: missing });
          dropRemovedPlugins(draft, installed);
        } else await create(deviceRequest(draft, installed));
        return;
      }
      if (!template || hasSetupErrors(setupErrors(template, setup))) return;
      const pluginId = template.transports.plugin?.id ?? '';
      const plugin = setup.transports.includes('plugin') ? await ensurePlugin(pluginId) : null;
      if (setup.transports.includes('plugin') && !plugin) return;
      await create(templateRequest(template, plugin));
    } finally {
      saving = false;
    }
  }

  function next(): void {
    if (step === 'details' && Object.keys(draftErrors(draft)).length > 0) {
      tried = true;
      return;
    }
    if (nextStep) open(current + 1);
    else void finish();
  }

  /** The step Next opens; none where it creates the device, before Commands or at the end. */
  const nextStep = $derived(steps.slice(current + 1).find((id) => id !== 'commands'));
  const nextLabel = $derived(
    nextStep
      ? t('device_new.next', { step: t(STEP_TITLES[nextStep].label) })
      : t('device_new.create'),
  );
  const nextDisabled = $derived(
    (step === 'type' && draft.kind === null && !fromTemplate) ||
      (step === 'template' && template === null),
  );
</script>

<WizardFrame
  label={t('device_new.steps')}
  counter={t('device_new.step_counter', { step: current + 1, total: steps.length })}
  steps={steps.map((id) => ({ id, label: t(STEP_TITLES[id].label) }))}
  {current}
  reachable={reached}
  onselect={open}
  question={t(STEP_TITLES[step].question)}
  help={t(STEP_TITLES[step].help)}
>
  {#if installing}
    <Banner message={t('device_new.installing', { name: installing.name ?? installing.id })} />
  {/if}

  {#if step === 'type'}
    <TypeStep
      kind={draft.kind}
      plugin={draft.plugins[0]}
      {fromTemplate}
      {plugins}
      {haBridge}
      {canInstall}
      installing={installing?.id ?? null}
      onkind={chooseKind}
      onplugin={choosePluginType}
      onoffer={(offer) => void install(offer).then((plugin) => plugin && choosePluginType(plugin))}
      ontemplate={() => {
        useTemplate(true);
        open(1);
      }}
    />
  {:else if step === 'details'}
    <DetailsStep
      {http}
      bind:draft
      {plugins}
      showErrors={tried}
      {canInstall}
      installing={installing?.id ?? null}
      onoffer={(offer) =>
        void install(offer).then((plugin) => plugin && togglePlugin(draft, plugin, true))}
    />
  {:else if step === 'icon'}
    <IconPicker
      label={t('device_new.step_icon')}
      choices={deviceIconChoices()}
      choicesCategory="devices"
      value={draft.icon}
      draw={drawDeviceIcon}
      {http}
      {snackbar}
      onchange={(key) => (draft.icon = key)}
    />
  {:else if step === 'template'}
    <TemplateListStep catalog={templates} picked={entry?.id} {opening} onpick={pickTemplate} />
  {:else if template}
    <TemplateSetupStep {template} bind:setup showErrors={tried} />
  {/if}

  {#if failure && stored}
    <Banner
      tone="warning"
      message={failure}
      action={{ label: t('device_new.read_again'), onclick: () => void readAgain() }}
    />
  {:else if failure}
    <Banner tone="error" message={failure} />
  {/if}

  {#snippet actions()}
    {#if stored}
      <Button href={'#' + fillPattern('/devices/:id', { id: stored.id })}>
        {t('device_new.open_created', { name: stored.name })}
      </Button>
    {:else}
      {#if current > 0}
        <Button variant="outlined" disabled={busy} onclick={() => open(current - 1)}>
          {t('actions.back')}
        </Button>
      {/if}
      <Button loading={saving} disabled={nextDisabled || installing !== null} onclick={next}>
        {nextLabel}
      </Button>
    {/if}
  {/snippet}
</WizardFrame>

<Dialog
  open={asking !== null}
  title={t('device_new.install_title', { name: asking?.entry.name ?? asking?.entry.id ?? '' })}
  message={t('device_new.install_message')}
  confirmLabel={t('plugins.install')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => asking?.answer(true)}
  oncancel={() => asking?.answer(false)}
/>
