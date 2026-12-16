<script lang="ts">
  import playIcon from '@phosphor-icons/core/assets/regular/play.svg?raw';
  import Button from '../../../lib/components/Button.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { formatNumber, t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { CommandsPartlySaved, type CommandFields } from '../../../lib/services/commands';
  import type {
    ArchiveCommand,
    ArchiveDevice,
    ArchiveManufacturer,
    ArchiveModel,
    HarmonyArchive,
  } from '../../../lib/services/harmony-archive';
  import type { Device } from '../../../lib/services/types';
  import { matcher, type TransportChoice } from '../devices';
  import { hasCommand, nameInSlot } from './add-command';
  import { archiveFields, isPowerCommand, named, suggest } from './archive';
  import CreatorStatus from './CreatorStatus.svelte';
  import { CreatorRequest } from './request.svelte';

  /**
   * The Logitech Harmony IR archive (UI_INVENTORY 7.4.02, legacy `#harmonySearchPanel`), read on
   * the Internet only once asked: a manufacturer, then a model; its specs; its commands, power ones
   * marked, filtered, each sent once to try it, picked and imported into the device at once.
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
  const playPaths = phosphorPaths(playIcon);
  let manufacturers = $state.raw<ArchiveManufacturer[] | null>(null);
  let models = $state.raw<ArchiveModel[]>([]);
  let model = $state.raw<Model | null>(null);
  let typedManufacturer = $state('');
  let typedModel = $state('');
  let query = $state('');
  let picked = $state.raw<ReadonlySet<string>>(new Set());
  // Each read counts: the answer to one made before another is dropped.
  let reads = 0;

  const manufacturer = $derived(manufacturers && named(manufacturers, typedManufacturer));
  const shown = $derived.by(() => {
    const matches = matcher(query);
    return (model?.commands ?? []).filter(({ name }) => matches(name));
  });
  // What Select all picks: the commands shown that the device lacks, never one it has.
  const addable = $derived(shown.filter((command) => !hasCommand(device, choice, command)));
  /** A picked command whose name the device has in the slot: the import replaces its code. */
  const replaces = (name: string) => picked.has(name) && nameInSlot(device, choice, name);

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
      (loaded) => {
        model = loaded;
        // The commands the device lacks are picked; those it has are left out.
        picked = new Set(
          loaded.commands
            .filter((command) => !hasCommand(device, choice, command))
            .map(({ name }) => name),
        );
      },
    );
  }

  function toggle(name: string, on: boolean): void {
    const others = [...picked].filter((other) => other !== name);
    picked = new Set(on ? [...others, name] : others);
  }

  function importPicked(commands: readonly ArchiveCommand[]): void {
    const chosen = commands.filter(({ name }) => picked.has(name));
    // Counted before the save: once the list is read again, every one of them is the device's.
    const replaced = chosen.filter(({ name }) => replaces(name)).length;
    void request
      .run(async () => {
        const said = await addAll(chosen.map(archiveFields)).catch((failure: unknown) => {
          // The first ones are on the device now: picked again, they would count as replaced.
          if (failure instanceof CommandsPartlySaved) {
            const stored = new Set(chosen.slice(0, failure.stored).map(({ name }) => name));
            picked = new Set([...picked].filter((name) => !stored.has(name)));
          }
          throw failure;
        });
        return replaced
          ? `${said} ${t('command_add.archive_replaced', { count: replaced })}`
          : said;
      })
      .then((done) => {
        if (done) picked = new Set();
      });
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
  <div class="tools">
    <TextField type="search" label={t('command_add.plugin_filter')} bind:value={query} />
    <Button
      size="small"
      variant="text"
      disabled={addable.every(({ name }) => picked.has(name))}
      onclick={() => (picked = new Set([...picked, ...addable.map(({ name }) => name)]))}
    >
      {t('ir_tools.select_all')}
    </Button>
    <Button
      size="small"
      variant="text"
      disabled={picked.size === 0}
      onclick={() => (picked = new Set())}
    >
      {t('ir_tools.clear')}
    </Button>
  </div>
  {#if shown.length > 0}
    <ListGroup label={t('command_add.archive_commands', { model: specs.model })}>
      {#each shown as command (command.name)}
        <ListRow
          title={command.name}
          subtitle={command.protocol}
          badges={[
            ...(isPowerCommand(specs, command) ? [{ label: t('command_add.archive_power') }] : []),
            ...(replaces(command.name)
              ? [{ label: t('command_add.archive_replaces') }]
              : hasCommand(device, choice, command)
                ? [{ label: t('command_add.added') }]
                : []),
          ]}
        >
          {#snippet leading()}
            <input
              type="checkbox"
              aria-label={command.name}
              checked={picked.has(command.name)}
              onchange={(event) => toggle(command.name, event.currentTarget.checked)}
            />
          {/snippet}
          {#snippet trailing()}
            <IconButton
              variant="ghost"
              aria-label={t('command_add.archive_test', { command: command.name })}
              disabled={request.busy}
              icon={playGlyph}
              onclick={() => void request.run(() => test(command.code))}
            />
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {:else}
    <EmptyState message={t('command_add.plugin_no_match', { query: query.trim() })} />
  {/if}
  <div class="actions">
    <Button disabled={request.busy || picked.size === 0} onclick={() => importPicked(commands)}>
      {t('command_add.archive_import', { count: picked.size })}
    </Button>
  </div>
{/snippet}

{#snippet playGlyph()}<Icon paths={playPaths} size={20} />{/snippet}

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

  .tools,
  .actions {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    gap: var(--space-2);
  }

  .tools > :global(:first-child) {
    flex: 1 1 16rem;
  }

  .actions {
    justify-content: flex-end;
  }

  input[type='checkbox'] {
    width: 1.25rem;
    height: 1.25rem;
    accent-color: var(--primary);
  }
</style>
