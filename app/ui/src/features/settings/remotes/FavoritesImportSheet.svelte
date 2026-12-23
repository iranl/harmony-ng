<script lang="ts">
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { isMacro, saveMacro, type CommandsHttp } from '../../../lib/services/commands';
  import type { Device } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { commandsOf, deviceById } from './button-map';
  import {
    channelFavorite,
    channelKeys,
    channelMacroName,
    channelSteps,
    favoritesRoom,
    hasChannelMacro,
    parseChannelList,
    planChannels,
    type ChannelProblem,
  } from './favorites-import';
  import type { ScreenButton } from './screen-buttons';

  /**
   * Imports an activity's favourites from a channel list (docs/UI_INVENTORY.md 11.3.21): pasted or
   * from a file (CSV, text or M3U). Each channel becomes a sequence of the channel device that
   * sends its digits, saved on the Hub at once, and a favourite bound to it, which the page saves
   * with the map.
   */
  interface Props {
    devices: readonly Device[];
    /** The device the list opens on: the activity's number pad device, else its first. */
    deviceId: string;
    /** How many favourites the activity has now. */
    current: number;
    http?: CommandsHttp;
    onimport: (favorites: ScreenButton[], replace: boolean) => void;
    onclose: () => void;
  }

  let { devices, deviceId, current, http = appHubHttp, onimport, onclose }: Props = $props();

  let text = $state('');
  let mode = $state<'append' | 'replace'>('append');
  let picked = $state<string | null>(null);
  let sendEnter = $state<boolean | null>(null);
  let busy = $state(false);
  let progress = $state<{ done: number; total: number } | null>(null);
  let error = $state<string | null>(null);

  /** The devices with every digit command: they can tune a channel. */
  const channelDevices = $derived(
    devices.filter((device) => channelKeys(commandsOf(device)).digits !== null),
  );
  const chosen = $derived(
    picked ??
      String(
        (channelDevices.find((device) => String(device.id) === deviceId) ?? channelDevices[0])
          ?.id ?? '',
      ),
  );
  const commands = $derived(commandsOf(deviceById(devices, chosen)));
  const keys = $derived(channelKeys(commands));
  // Enter goes after the digits when the device has it, unless turned off.
  const enter = $derived(keys.enter !== null && (sendEnter ?? true));
  const replace = $derived(mode === 'replace');
  const planned = $derived(
    planChannels(parseChannelList(text), favoritesRoom(current, replace), enter),
  );
  const ok = $derived(planned.filter((line) => line.problem === null));
  const skipped = $derived(planned.length - ok.length);

  const PROBLEMS: Record<ChannelProblem, string> = {
    no_number: 'favorites_import.no_number',
    too_long: 'favorites_import.too_long',
    duplicate: 'favorites_import.duplicate',
    over_limit: 'favorites_import.over_limit',
  };

  const problem = $derived(
    channelDevices.length === 0
      ? t('favorites_import.no_device')
      : planned.length > 0 && ok.length === 0
        ? t('favorites_import.nothing')
        : null,
  );

  async function readFile(event: Event): Promise<void> {
    const file = (event.currentTarget as HTMLInputElement).files?.[0];
    if (file) text = await file.text();
  }

  async function submit(): Promise<void> {
    if (problem || ok.length === 0 || busy || !keys.digits) return;
    busy = true;
    error = null;
    const digits = keys.digits;
    const enterKey = enter ? keys.enter : null;
    try {
      const todo = ok.filter(
        (line) =>
          !hasChannelMacro(commands, line.channel, channelSteps(line.channel, digits, enterKey)),
      );
      progress = { done: 0, total: todo.length };
      // One at a time: each save rewrites the device's file on the Hub.
      for (const line of todo) {
        const name = channelMacroName(line.channel);
        const old = commands.find(
          (command) => isMacro(command) && command.name.toLowerCase() === name.toLowerCase(),
        );
        await saveMacro(http, chosen, {
          name,
          oldName: old?.name ?? '',
          commandId: old?.id === undefined ? '' : String(old.id),
          commandClass: 'fire_once',
          steps: channelSteps(line.channel, digits, enterKey),
        });
        progress = { done: progress.done + 1, total: progress.total };
      }
      onimport(
        ok.map((line) => channelFavorite(line, chosen)),
        replace,
      );
    } catch (failure) {
      error = t('favorites_import.failed', {
        done: progress?.done ?? 0,
        error: errorMessage(failure),
      });
    } finally {
      busy = false;
    }
  }
</script>

<FormSheet
  open
  title={t('favorites_import.title')}
  closeLabel={t('actions.close')}
  message={t('favorites_import.message')}
  submitLabel={ok.length
    ? t('favorites_import.submit_count', { count: ok.length })
    : t('favorites_import.submit')}
  {busy}
  error={problem ?? error}
  onsubmit={() => void submit()}
  {onclose}
>
  <TextField
    label={t('favorites_import.list')}
    hint={t('favorites_import.list_hint')}
    rows={8}
    code
    disabled={busy}
    bind:value={text}
  />
  <label class="file">
    <span>{t('favorites_import.file')}</span>
    <input
      type="file"
      accept=".csv,.txt,.tsv,.m3u,.m3u8,text/plain,text/csv"
      disabled={busy}
      onchange={(event) => void readFile(event)}
    />
  </label>
  {#if channelDevices.length > 0}
    <SelectField
      disabled={busy}
      label={t('favorites_import.device')}
      value={chosen}
      options={channelDevices.map((device) => ({ value: String(device.id), label: device.name }))}
      onchange={(value) => (picked = value)}
    />
    {#if keys.enter}
      <SwitchRow
        disabled={busy}
        label={t('favorites_import.enter', { command: keys.enter.name })}
        checked={enter}
        onchange={(on) => (sendEnter = on)}
      />
    {/if}
  {/if}
  <RadioGroup
    label={t('favorites_import.mode')}
    disabled={busy}
    bind:value={mode}
    options={[
      { value: 'append', label: t('favorites_import.append', { count: current }) },
      { value: 'replace', label: t('favorites_import.replace') },
    ]}
  />
  {#if planned.length > 0}
    <p class="note">
      {t('favorites_import.summary', { count: ok.length, skipped })}
    </p>
    <ol class="preview" aria-label={t('favorites_import.preview')}>
      {#each planned as line (line.line)}
        <li class:skipped={line.problem !== null}>
          <span class="channel">{line.channel || '—'}</span>
          <span class="label">{line.label}</span>
          {#if line.problem}
            <span class="problem">{t(PROBLEMS[line.problem], { line: line.line })}</span>
          {/if}
        </li>
      {/each}
    </ol>
  {/if}
  {#if progress && busy}
    <p class="note" role="status">
      {t('favorites_import.saving', { done: progress.done, total: progress.total })}
    </p>
  {/if}
</FormSheet>

<style>
  .file {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .preview {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    max-height: 16rem;
    margin: 0;
    padding: 0;
    overflow-y: auto;
    list-style: none;
  }

  .preview li {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
    align-items: baseline;
  }

  .preview .channel {
    min-width: 3.5em;
    font-variant-numeric: tabular-nums;
    font-weight: 600;
  }

  .preview .skipped {
    color: var(--text-variant);
  }

  .preview .problem {
    font-size: var(--size-caption);
    color: var(--error);
  }
</style>
