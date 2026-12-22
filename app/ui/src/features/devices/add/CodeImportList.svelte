<script lang="ts">
  import playIcon from '@phosphor-icons/core/assets/regular/play.svg?raw';
  import type { BadgeProps } from '../../../lib/components/Badge.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { formatNumber, t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { untrack } from 'svelte';
  import { CommandsPartlySaved, type CommandFields } from '../../../lib/services/commands';
  import type { Device } from '../../../lib/services/types';
  import { matcher, nameKey, type TransportChoice } from '../devices';
  import {
    hasCommand,
    importFields,
    nameInSlot,
    namesOfCode,
    type ImportCode,
  } from './add-command';
  import { REMOTE_COMMANDS_MAX } from './climate';
  import type { CreatorRequest } from './request.svelte';

  /**
   * Commands read from a database or a pasted list, to import into the device (UI_INVENTORY
   * 7.4.02 to 7.4.04): filtered, each sent once to try it, picked and imported at once. Those the
   * device lacks start picked, up to what a remote takes of a device; one it has, picked by hand,
   * replaces its code; one without a code is shown, not picked. A command left out says why. A
   * new list (another model or file) is a new component.
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    /** Accessible name of the list. */
    label: string;
    commands: readonly ImportCode[];
    /** The creator's request: its status line says what a test or the import did. */
    request: CreatorRequest;
    /** More pills of a command, before Added or Replaces. */
    badges?: (command: ImportCode) => BadgeProps[];
    test: (code: string) => Promise<string>;
    addAll: (fields: readonly CommandFields[]) => Promise<string>;
    /**
     * Which of the commands the device lacks are picked (all without it). A new rule picks them
     * again, as a SmartIR air conditioner's picker does when a mode or a temperature changes.
     */
    pick?: (command: ImportCode) => boolean;
  }

  let {
    device,
    choice,
    label,
    commands,
    request,
    badges = () => [],
    test,
    addAll,
    pick,
  }: Props = $props();

  const playPaths = phosphorPaths(playIcon);
  const sendable = ({ code }: ImportCode) => code !== '';
  const lacks = (command: ImportCode) => sendable(command) && !hasCommand(device, choice, command);
  let query = $state('');
  /** Without a rule, the first ones that fit on the device; a rule's own choice is not cut. */
  const picksOf = (rule: typeof pick) =>
    new Set(
      commands
        .filter((each) => lacks(each) && (rule?.(each) ?? true))
        .slice(0, rule ? undefined : Math.max(0, REMOTE_COMMANDS_MAX - device.commands.length))
        .map(({ name }) => name),
    );
  // svelte-ignore state_referenced_locally
  let picked = $state.raw<ReadonlySet<string>>(picksOf(pick));
  // A new rule picks again; a list read again after an import keeps the picks made by hand.
  // svelte-ignore state_referenced_locally
  let rule = pick;
  $effect(() => {
    if (pick === rule) return;
    rule = pick;
    untrack(() => (picked = picksOf(pick)));
  });
  /** The picks that add a command rather than replace one. */
  const added = $derived([...picked].filter((name) => !nameInSlot(device, choice, name)).length);
  /** How many commands the device would have after the import. */
  const commandsAfter = $derived(device.commands.length + added);
  const tooMany = $derived(added > 0 && commandsAfter > REMOTE_COMMANDS_MAX);
  const readable = $derived(commands.filter(sendable).length);

  const shown = $derived.by(() => {
    const matches = matcher(query);
    return commands.filter(({ name }) => matches(name));
  });
  // What Select all picks: the commands shown that the device lacks, never one it has.
  const addable = $derived(shown.filter(lacks));
  /** A picked command whose name the device has in the slot: the import replaces its code. */
  const replaces = (name: string) => picked.has(name) && nameInSlot(device, choice, name);

  function stateBadges(command: ImportCode): BadgeProps[] {
    if (!sendable(command)) return [{ label: t('command_add.import_skipped') }];
    if (replaces(command.name)) return [{ label: t('command_add.import_replaces') }];
    return hasCommand(device, choice, command) ? [{ label: t('command_add.added') }] : [];
  }

  /** Why a command is not picked, when the reason is not the user's own choice. */
  function whyNot(command: ImportCode): string | undefined {
    if (!sendable(command)) return command.problem;
    const { name, code } = command;
    if (picked.has(name)) return undefined;
    const holders = namesOfCode(device, choice, code);
    if (nameInSlot(device, choice, name)) {
      return holders.some((holder) => nameKey(holder) === nameKey(name))
        ? undefined
        : t('command_add.import_why_name_taken');
    }
    if (holders.length > 0) return t('command_add.import_why_has_code', { command: holders[0] });
    return !pick && commandsAfter >= REMOTE_COMMANDS_MAX
      ? t('command_add.import_why_full', { max: REMOTE_COMMANDS_MAX })
      : undefined;
  }

  function toggle(name: string, on: boolean): void {
    const others = [...picked].filter((other) => other !== name);
    picked = new Set(on ? [...others, name] : others);
  }

  function importPicked(): void {
    const chosen = commands.filter((each) => sendable(each) && picked.has(each.name));
    // Counted before the save: once the list is read again, every one of them is the device's.
    const replaced = chosen.filter(({ name }) => replaces(name)).length;
    void request
      .run(async () => {
        const said = await addAll(chosen.map(importFields)).catch((failure: unknown) => {
          // The first ones are on the device now: picked again, they would count as replaced.
          if (failure instanceof CommandsPartlySaved) {
            const stored = new Set(chosen.slice(0, failure.stored).map(({ name }) => name));
            picked = new Set([...picked].filter((name) => !stored.has(name)));
          }
          throw failure;
        });
        return replaced ? `${said} ${t('command_add.import_replaced', { count: replaced })}` : said;
      })
      .then((done) => {
        if (done) picked = new Set();
      });
  }
</script>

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
{#if readable < commands.length}
  <p class="note">
    {t('command_add.import_readable', {
      count: formatNumber(readable),
      total: formatNumber(commands.length),
    })}
  </p>
{/if}
{#if shown.length > 0}
  <ListGroup {label}>
    <!-- A skipped command may have the name of another: the command itself is the key. -->
    {#each shown as command (command)}
      <ListRow
        title={command.name}
        subtitle={[command.detail, whyNot(command)].filter(Boolean).join(' · ')}
        badges={[...badges(command), ...stateBadges(command)]}
      >
        {#snippet leading()}
          <input
            type="checkbox"
            aria-label={command.name}
            disabled={!sendable(command)}
            checked={sendable(command) && picked.has(command.name)}
            onchange={(event) => toggle(command.name, event.currentTarget.checked)}
          />
        {/snippet}
        {#snippet trailing()}
          {#if sendable(command)}
            <IconButton
              variant="ghost"
              aria-label={t('command_add.import_test', { command: command.name })}
              disabled={request.busy}
              icon={playGlyph}
              onclick={() => void request.run(() => test(command.code))}
            />
          {/if}
        {/snippet}
      </ListRow>
    {/each}
  </ListGroup>
{:else}
  <EmptyState message={t('command_add.plugin_no_match', { query: query.trim() })} />
{/if}
{#if tooMany}
  <p class="problem" role="alert">
    {t('command_add.import_too_many', { max: REMOTE_COMMANDS_MAX, total: commandsAfter })}
  </p>
{/if}
<div class="actions">
  <Button disabled={request.busy || picked.size === 0 || tooMany} onclick={importPicked}>
    {t('command_add.import_selected', { count: picked.size })}
  </Button>
</div>

{#snippet playGlyph()}<Icon paths={playPaths} size={20} />{/snippet}

<style>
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

  .note,
  .problem {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .problem {
    color: var(--error);
  }

  input[type='checkbox'] {
    width: 1.25rem;
    height: 1.25rem;
    accent-color: var(--primary);
  }
</style>
