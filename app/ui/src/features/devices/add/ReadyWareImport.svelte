<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { CommandFields } from '../../../lib/services/commands';
  import type { Device } from '../../../lib/services/types';
  import type { TransportChoice } from '../devices';
  import type { ImportCode } from './add-command';
  import CodeImportList from './CodeImportList.svelte';
  import CreatorStatus from './CreatorStatus.svelte';
  import {
    readReadyWare,
    readyWareFinder,
    ReadyWareError,
    READYWARE_FILE_LIMIT,
  } from './readyware';
  import { CreatorRequest } from './request.svelte';

  /**
   * ReadyWare's Remote Finder opens in the
   * browser to find the remote and download its HarmonyNG batch JSON, whose infrared commands
   * are then imported here (`CodeImportList`). The file is read in the page only.
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    test: (code: string) => Promise<string>;
    addAll: (fields: readonly CommandFields[]) => Promise<string>;
    /** Opens Remote Finder; a test passes its own. */
    openUrl?: (url: string) => void;
  }

  let {
    device,
    choice,
    test,
    addAll,
    openUrl = (url) => window.open(url, '_blank', 'noopener'),
  }: Props = $props();

  const request = new CreatorRequest();
  let query = $state('');
  let fileInput = $state<HTMLInputElement>();
  let opened = $state.raw<{ name: string; commands: ImportCode[] } | null>(null);

  function read(file: File): void {
    opened = null;
    void request.run(async () => {
      let found;
      try {
        if (file.size > READYWARE_FILE_LIMIT)
          throw new ReadyWareError('command_add.readyware_not_json');
        found = readReadyWare(await file.text());
      } catch (failure) {
        throw failure instanceof ReadyWareError ? new Error(t(failure.key)) : failure;
      }
      opened = { name: file.name, commands: found.commands };
      return found.skipped > 0 ? t('command_add.readyware_skipped', { count: found.skipped }) : '';
    });
  }
</script>

<p class="note">{t('command_add.readyware_steps')}</p>
<form
  class="search"
  onsubmit={(event) => {
    event.preventDefault();
    openUrl(readyWareFinder(query));
  }}
>
  <TextField type="search" label={t('command_add.readyware_search')} bind:value={query} />
  <Button type="submit" variant="outlined">{t('command_add.readyware_open')}</Button>
</form>
<div class="actions">
  <Button loading={request.busy} onclick={() => fileInput?.click()}>
    {t('command_add.readyware_file')}
  </Button>
</div>
<input
  bind:this={fileInput}
  class="file"
  type="file"
  accept=".json,application/json"
  aria-label={t('command_add.readyware_file')}
  onchange={(event) => {
    const file = event.currentTarget.files?.[0];
    event.currentTarget.value = '';
    if (file) read(file);
  }}
/>
<CreatorStatus {request} />
{#if opened}
  {#key opened}
    <CodeImportList
      {device}
      {choice}
      label={t('command_add.readyware_commands', { file: opened.name })}
      commands={opened.commands}
      {request}
      {test}
      {addAll}
    />
  {/key}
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

  .search > :global(:first-child) {
    flex: 1 1 14rem;
  }

  .actions {
    display: flex;
    justify-content: flex-end;
  }

  .file {
    display: none;
  }
</style>
