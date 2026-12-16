<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { formatNumber, t } from '../../../lib/i18n/index.svelte';
  import type { CommandFields } from '../../../lib/services/commands';
  import {
    COMMUNITY_SOURCES,
    searchFiles,
    type CommunityFile,
    type CommunityIr,
    type CommunitySource,
  } from '../../../lib/services/community-ir';
  import type { IrFileCommand } from '../../../lib/services/ir-files';
  import type { Device } from '../../../lib/services/types';
  import type { TransportChoice } from '../devices';
  import CodeImportList from './CodeImportList.svelte';
  import { communityCode, SOURCE_NAMES } from './community';
  import CreatorStatus from './CreatorStatus.svelte';
  import { CreatorRequest } from './request.svelte';

  /**
   * The community databases (UI_INVENTORY 7.4.03, legacy `#legacyDbSearchPanel`): a database's
   * list of files, read on the Internet only when a search asks for it, searched by brand and
   * model; a file's commands, read when picked, to import (`CodeImportList`).
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    community: Pick<CommunityIr, 'files' | 'commands'>;
    test: (code: string) => Promise<string>;
    addAll: (fields: readonly CommandFields[]) => Promise<string>;
  }

  let { device, choice, community, test, addAll }: Props = $props();

  interface Opened {
    readonly file: CommunityFile;
    readonly commands: IrFileCommand[];
  }

  const request = new CreatorRequest();
  let source = $state<CommunitySource>('flipper');
  let query = $state('');
  /** The files the last search found. */
  let found = $state.raw<CommunityFile[]>([]);
  let opened = $state.raw<Opened | null>(null);
  // Each read counts: the answer to one made before another is dropped.
  let reads = 0;

  const sourceOptions = COMMUNITY_SOURCES.map((value) => ({ value, label: SOURCE_NAMES[value] }));

  /**
   * Runs a read; its answer is kept only while no other read came after it, and what `then`
   * says is the status line.
   */
  function read<T>(work: () => Promise<T>, then: (value: T) => string): void {
    const mine = ++reads;
    void request.run(async () => {
      const value = await work();
      return mine === reads ? then(value) : '';
    });
  }

  function search(): void {
    const asked = { source, query: query.trim() };
    opened = null;
    read(
      () => community.files(asked.source),
      (files) => {
        const search = searchFiles(files, asked.query);
        found = search.files;
        if (search.total === 0) {
          return t('command_add.community_none', { source: SOURCE_NAMES[asked.source] });
        }
        return search.total > found.length
          ? t('command_add.community_first', {
              count: formatNumber(found.length),
              total: formatNumber(search.total),
            })
          : t('command_add.community_found', { count: search.total });
      },
    );
  }

  function open(file: CommunityFile): void {
    opened = null;
    read(
      () => community.commands(file),
      (commands) => {
        opened = { file, commands };
        return '';
      },
    );
  }
</script>

<p class="note">{t('command_add.community_notice')}</p>
<form
  class="search"
  onsubmit={(event) => {
    event.preventDefault();
    search();
  }}
>
  <SelectField
    label={t('command_add.community_source')}
    options={sourceOptions}
    value={source}
    onchange={(value) => (source = value as CommunitySource)}
  />
  <TextField type="search" label={t('command_add.community_query')} bind:value={query} />
  <Button type="submit" loading={request.busy}>{t('command_add.community_search')}</Button>
</form>
<CreatorStatus {request} />
<!-- Once a file is open the list folds away, so its commands come first. -->
{#if opened}
  <ListGroup label={t('command_add.community_file')}>
    <ListRow title={opened.file.label} subtitle={opened.file.path}>
      {#snippet trailing()}
        <Button size="small" variant="text" onclick={() => (opened = null)}>
          {t('command_add.community_other_files')}
        </Button>
      {/snippet}
    </ListRow>
  </ListGroup>
{:else if found.length > 0}
  <ListGroup label={t('command_add.community_files')}>
    <!-- Two models may share a file: a row each. -->
    {#each found as file (`${file.path} ${file.label}`)}
      <ListRow title={file.label} subtitle={file.path} chevron onclick={() => open(file)} />
    {/each}
  </ListGroup>
{/if}
{#if opened}
  {#if opened.commands.length === 0}
    <p class="note">{t('command_add.community_empty', { file: opened.file.label })}</p>
  {:else}
    {#key opened}
      <CodeImportList
        {device}
        {choice}
        label={t('command_add.community_commands', { file: opened.file.label })}
        commands={opened.commands.map(communityCode)}
        {request}
        {test}
        {addAll}
      />
    {/key}
    <p class="note">
      {t('command_add.community_readable', {
        count: formatNumber(opened.commands.filter(({ code }) => code !== '').length),
        total: formatNumber(opened.commands.length),
      })}
    </p>
  {/if}
{/if}

<style>
  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .search {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    gap: var(--space-2);
  }

  .search > :global(:nth-child(2)) {
    flex: 1 1 14rem;
  }
</style>
