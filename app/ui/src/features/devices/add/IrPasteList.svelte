<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { CommandFields } from '../../../lib/services/commands';
  import type { Device } from '../../../lib/services/types';
  import type { TransportChoice } from '../devices';
  import type { ImportCode } from './add-command';
  import CodeImportList from './CodeImportList.svelte';
  import CreatorStatus from './CreatorStatus.svelte';
  import { listCode, readCodeList } from './paste-list';
  import { CreatorRequest } from './request.svelte';

  /**
   * Commands from a pasted list, one per line (roadmap 6.5): read when asked, each line shown with
   * its command or why it has none, to import (`CodeImportList`).
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    test: (code: string) => Promise<string>;
    addAll: (fields: readonly CommandFields[]) => Promise<string>;
  }

  let { device, choice, test, addAll }: Props = $props();

  interface Preview {
    readonly text: string;
    readonly commands: ImportCode[];
  }

  /** Codes are the same in every language. */
  const EXAMPLE = [
    'Power: 0000 006D 0022 0002 0157 00AC …',
    'Mute, 0x20DF906F',
    'Input 9000 -4500 560 -560 …',
  ].join('\n');

  const request = new CreatorRequest();
  const router = getRouter();
  let text = $state('');
  let read = $state.raw<Preview | null>(null);
  /** The text whose commands were imported: leaving loses nothing of it. */
  let imported = $state('');
  // A preview is of the text it was read from: an edit puts it away.
  const preview = $derived(read?.text === text ? read : null);
  const empty = $derived(preview?.commands.length === 0);
  guardUnsavedChanges(() => text.trim() !== '' && text !== imported);

  async function importAll(fields: readonly CommandFields[]): Promise<string> {
    const from = text;
    const said = await addAll(fields);
    imported = from;
    if (router.leavePending) router.confirmLeave();
    return said;
  }
</script>

<form
  onsubmit={(event) => {
    event.preventDefault();
    request.reset();
    read = { text, commands: readCodeList(text).map(listCode) };
  }}
>
  <TextField
    label={t('command_add.paste_list_text')}
    rows={6}
    code
    placeholder={EXAMPLE}
    hint={t('command_add.paste_list_hint')}
    error={empty ? t('command_add.paste_required') : undefined}
    bind:value={text}
  />
  <Button type="submit" variant="outlined">{t('command_add.paste_list_preview')}</Button>
</form>
<CreatorStatus {request} />
{#if preview && !empty}
  {#key preview}
    <CodeImportList
      {device}
      {choice}
      label={t('command_add.paste_list_commands')}
      commands={preview.commands}
      {request}
      {test}
      addAll={importAll}
    />
  {/key}
{/if}

<style>
  form {
    display: flex;
    flex-direction: column;
    align-items: flex-end;
    gap: var(--space-3);
  }

  form > :global(:first-child) {
    width: 100%;
  }
</style>
