<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { formatNumber, t } from '../../../lib/i18n/index.svelte';
  import type { CommandFields } from '../../../lib/services/commands';
  import type {
    ArchiveCommand,
    ArchiveDevice,
    ArchiveManufacturer,
    ArchiveModel,
    HarmonyArchive,
  } from '../../../lib/services/harmony-archive';
  import type { Device } from '../../../lib/services/types';
  import type { TransportChoice } from '../devices';
  import { archiveCode, isPowerCommand, named, suggest } from './archive';
  import CodeImportList from './CodeImportList.svelte';
  import CreatorStatus from './CreatorStatus.svelte';
  import { CreatorRequest } from './request.svelte';

  /**
   * The Logitech Harmony IR archive (UI_INVENTORY 7.4.02, legacy `#harmonySearchPanel`), read on
   * the Internet only once asked: a manufacturer, then a model; its specs; its commands, power ones
   * marked, to import (`CodeImportList`).
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    archive: Pick<HarmonyArchive, 'manufacturers' | 'models' | 'device' | 'codeset'>;
    test: (code: string) => Promise<string>;
    addAll: (fields: readonly CommandFields[]) => Promise<string>;
  }

  let { device, choice, archive, test, addAll }: Props = $props();

  interface Model {
    readonly device: ArchiveDevice;
    readonly commands: ArchiveCommand[];
  }

  const uid = $props.id();
  const request = new CreatorRequest();
  let manufacturers = $state.raw<ArchiveManufacturer[] | null>(null);
  let models = $state.raw<ArchiveModel[]>([]);
  let model = $state.raw<Model | null>(null);
  let typedManufacturer = $state('');
  let typedModel = $state('');
  // Each read counts: the answer to one made before another is dropped.
  let reads = 0;

  const manufacturer = $derived(manufacturers && named(manufacturers, typedManufacturer));

  /** Runs a read of the archive; its answer is kept only while no other read came after it. */
  function read<T>(work: () => Promise<T>, then: (value: T) => void): void {
    const mine = ++reads;
    void request.run(async () => {
      const value = await work();
      if (mine === reads) then(value);
      return '';
    });
  }

  function open(): void {
    read(
      () => archive.manufacturers(),
      (list) => (manufacturers = list),
    );
  }

  function chooseManufacturer(text: string): void {
    typedManufacturer = text;
    typedModel = '';
    models = [];
    model = null;
    const found = manufacturers && named(manufacturers, text);
    if (found)
      read(
        () => archive.models(found),
        (list) => (models = list),
      );
  }

  function chooseModel(text: string): void {
    typedModel = text;
    model = null;
    const found = models.find((each) => each.model.toLowerCase() === text.trim().toLowerCase());
    if (!manufacturer || !found) return;
    const from = manufacturer;
    read(
      async () => {
        const chosen = await archive.device(from, found);
        return { device: chosen, commands: await archive.codeset(chosen) };
      },
      (loaded) => (model = loaded),
    );
  }
</script>

{#if manufacturers === null}
  <p class="note">{t('command_add.archive_notice')}</p>
  <CreatorStatus {request} />
  <div class="actions">
    <Button loading={request.busy} onclick={open}>{t('command_add.archive_open')}</Button>
  </div>
{:else}
  <TextField
    label={t('command_add.archive_manufacturer')}
    list={`${uid}-manufacturers`}
    autocomplete="off"
    value={typedManufacturer}
    oninput={(event) => chooseManufacturer(event.currentTarget.value)}
  />
  <datalist id={`${uid}-manufacturers`}>
    {#each suggest(manufacturers, typedManufacturer, ({ name }) => name) as each (each.slug)}
      <option value={each.name}>{formatNumber(each.count)}</option>
    {/each}
  </datalist>
  {#if manufacturer}
    <TextField
      label={t('command_add.archive_model')}
      list={`${uid}-models`}
      autocomplete="off"
      disabled={models.length === 0}
      value={typedModel}
      oninput={(event) => chooseModel(event.currentTarget.value)}
    />
    <datalist id={`${uid}-models`}>
      {#each suggest(models, typedModel, (each) => each.model) as each (each.file)}
        <option value={each.model}></option>
      {/each}
    </datalist>
  {/if}
  <CreatorStatus {request} />
  {#if model}
    {@render commandsOf(model)}
  {/if}
{/if}

{#snippet commandsOf({ device: specs, commands }: Model)}
  <ul class="specs" aria-label={t('command_add.archive_specs')}>
    <li>
      {t(
        specs.power.type === 'toggle'
          ? 'command_add.archive_power_toggle'
          : 'command_add.archive_power_discrete',
      )}
    </li>
    {#if specs.inputs.length > 0}
      <li>{t('command_add.archive_inputs', { inputs: specs.inputs.join(', ') })}</li>
    {/if}
    {#if specs.powerOnDelayMs !== undefined}
      <li>
        {t('command_add.archive_warm_up', { seconds: formatNumber(specs.powerOnDelayMs / 1000) })}
      </li>
    {/if}
  </ul>
  {#key model}
    <CodeImportList
      {device}
      {choice}
      label={t('command_add.archive_commands', { model: specs.model })}
      commands={commands.map(archiveCode)}
      {request}
      badges={(command) =>
        isPowerCommand(specs, command) ? [{ label: t('command_add.archive_power') }] : []}
      {test}
      {addAll}
    />
  {/key}
{/snippet}

<style>
  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .specs {
    margin: 0;
    padding-left: var(--space-4);
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
  }
</style>
