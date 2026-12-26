<script lang="ts">
  import checkIcon from '@phosphor-icons/core/assets/regular/check.svg?raw';
  import { onMount, tick } from 'svelte';
  import Badge from '../../lib/components/Badge.svelte';
  import Chip from '../../lib/components/Chip.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { Device } from '../../lib/services/types';
  import { replacedBySlider } from './ha-value';
  import { choiceBadge, isChosen, type CommandChoice } from './command-choice';
  import {
    commandDetails,
    commandKey,
    commandMatches,
    commandTitle,
    deviceCommands,
    matcher,
    type CommandMatch,
  } from './devices';

  /**
   * One command among those of several devices (docs/UI_DESIGN.md 8): the chips choose the device
   * whose commands are listed, the search looks in every device, that one first, and a press
   * picks. A Home Assistant button that the device's slider replaces on a key is left out, unless
   * it is the current one. The focus stays in the search field, whose arrow keys and Enter work
   * the list.
   */
  interface Props {
    /** The devices to pick from, in the order of their chips. */
    devices: readonly Device[];
    /** Every device of the Hub, for the names of Home Assistant commands on Combined devices. */
    inventory?: readonly Device[];
    current: CommandChoice;
    onpick: (match: CommandMatch) => void;
    /** Offers "do nothing" above the commands. */
    onnone?: () => void;
    /** Starts in the search field, but with a finger: the phone's keyboard would hide the list. */
    autofocus?: boolean;
  }

  let {
    devices,
    inventory = devices,
    current,
    onpick,
    onnone,
    autofocus = false,
  }: Props = $props();

  /** Rows drawn at a time; the next ones come as the list scrolls to its end. */
  const BATCH = 60;
  const PAGE = 8;

  const uid = $props.id();
  const listId = `${uid}-list`;
  const searchId = `${uid}-search`;
  const checkPaths = phosphorPaths(checkIcon);

  let query = $state('');
  let chips = $state<HTMLElement>();
  let list = $state<HTMLElement>();

  let deviceId = $derived(
    String((devices.find(({ id }) => String(id) === current.deviceId) ?? devices[0])?.id ?? ''),
  );
  const isShown = (device: Device) => String(device.id) === deviceId;
  const searching = $derived(query.trim() !== '');

  const offeredCommands = (device: Device) =>
    deviceCommands(device).filter(
      (match) => isChosen(match, current) || !replacedBySlider(device, match.command),
    );

  const matches = $derived.by(() => {
    const shown = devices.filter(isShown);
    if (!searching) return shown.flatMap(offeredCommands);
    // Each word is in the command or in its device's name: "tv mute" finds the TV's Mute.
    const words = query.trim().split(/\s+/).map(matcher);
    return [...shown, ...devices.filter((device) => !isShown(device))]
      .flatMap(offeredCommands)
      .filter(({ device, command }) =>
        words.every(
          (word) => word(device.name) || commandMatches(word, device, command, inventory),
        ),
      );
  });
  /** The rows of the list; null is "do nothing". */
  const rows = $derived<(CommandMatch | null)[]>(
    onnone && !searching ? [null, ...matches] : matches,
  );
  const isCurrent = (row: CommandMatch | null) =>
    row ? isChosen(row, current) : current.deviceId === '';

  /** The row Enter picks: the current command, or the first one found. */
  let active = $derived(searching ? 0 : rows.findIndex(isCurrent));
  let limit = $derived(rows.length && BATCH);
  const visible = $derived(rows.slice(0, Math.max(limit, active + BATCH / 2)));

  function centre(scroller: HTMLElement | undefined, selector: string): void {
    const child = scroller?.querySelector<HTMLElement>(selector);
    scroller?.scrollTo?.({
      left: child ? child.offsetLeft - (scroller.clientWidth - child.offsetWidth) / 2 : 0,
      top: child ? child.offsetTop - (scroller.clientHeight - child.offsetHeight) / 2 : 0,
    });
  }

  // Another device or search shows its own current command, or its start.
  $effect(() => {
    void rows;
    centre(list, '[aria-selected="true"]');
  });

  onMount(() => {
    centre(chips, '[aria-pressed="true"]');
    // After the sheet around it has put the focus on its first control.
    if (autofocus && window.matchMedia?.('(pointer: fine)').matches) {
      void tick().then(() => document.getElementById(searchId)?.focus());
    }
  });

  function pick(row: CommandMatch | null | undefined): void {
    if (row) onpick(row);
    else if (row === null) onnone?.();
  }

  const STEPS: Readonly<Record<string, number>> = {
    ArrowDown: 1,
    ArrowUp: -1,
    PageDown: PAGE,
    PageUp: -PAGE,
  };

  async function onkeydown(event: KeyboardEvent): Promise<void> {
    if (event.isComposing) return;
    if (event.key === 'Enter') {
      // Not the submit of a form around the picker.
      event.preventDefault();
      pick(rows[active]);
      return;
    }
    const step = STEPS[event.key];
    if (step === undefined) return;
    event.preventDefault();
    active = Math.min(Math.max(active + step, 0), rows.length - 1);
    await tick();
    list?.querySelector('.active')?.scrollIntoView({ block: 'nearest' });
  }

  function onscroll(): void {
    if (list && list.scrollTop + 2 * list.clientHeight > list.scrollHeight) {
      limit = Math.min(visible.length + BATCH, rows.length);
    }
  }
</script>

<div class="picker">
  {#if devices.length > 1}
    <div class="chips" role="group" aria-label={t('terms.device')} bind:this={chips}>
      {#each devices as device (device.id)}
        <Chip
          variant="filter"
          label={device.name}
          bind:selected={() => isShown(device), () => (deviceId = String(device.id))}
        />
      {/each}
    </div>
  {/if}
  <TextField
    id={searchId}
    type="search"
    label={t('remote.search_commands')}
    autocomplete="off"
    role="combobox"
    aria-autocomplete="list"
    aria-expanded={rows.length > 0}
    aria-controls={rows.length > 0 ? listId : undefined}
    aria-activedescendant={rows[active] === undefined ? undefined : `${uid}-${active}`}
    bind:value={query}
    {onkeydown}
  />
  <p class="count" role="status">{t('counts.commands', { count: matches.length })}</p>
  <div class="results">
    {#if rows.length > 0}
      <div
        id={listId}
        class="list"
        role="listbox"
        aria-label={t('remotes.target_command')}
        bind:this={list}
        {onscroll}
      >
        {#each visible as row, index (row ? commandKey(row) : '')}
          {@const chosen = isCurrent(row)}
          {@const details = row
            ? [
                ...(searching ? [row.device.name] : []),
                ...commandDetails(row.device, row.command),
              ].join(' · ')
            : ''}
          {@const badge = row && choiceBadge(row)}
          <button
            type="button"
            id={`${uid}-${index}`}
            class="row"
            class:active={index === active}
            role="option"
            aria-selected={chosen}
            tabindex="-1"
            onclick={() => pick(row)}
          >
            <span class="text">
              <span>
                {row ? commandTitle(row.device, row.command, inventory) : t('remotes.action_none')}
              </span>
              {#if details}<span class="details">{details}</span>{/if}
            </span>
            {#if badge}<Badge label={badge} />{/if}
            {#if chosen}<span class="check"><Icon paths={checkPaths} size={20} /></span>{/if}
          </button>
        {/each}
      </div>
    {:else}
      <p class="none">
        {searching
          ? t('devices.no_command_match', { query: query.trim() })
          : t('devices.no_commands')}
      </p>
    {/if}
  </div>
</div>

<style>
  .picker {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    min-width: 0;
  }

  /* One line that a finger slides; with a mouse, lines that wrap, two and a half in view. The
     padding keeps the chips' 48 px hit area and focus ring inside. */
  .chips {
    position: relative;
    display: flex;
    flex: none;
    gap: var(--space-2);
    margin: 0 calc(-1 * var(--space-2));
    padding: var(--space-2);
    overflow-x: auto;
    scrollbar-width: none;
  }

  .chips > :global(*) {
    flex: none;
  }

  @media (pointer: fine) {
    .chips {
      flex-wrap: wrap;
      row-gap: var(--space-4);
      max-height: 120px;
      overflow: hidden auto;
      scrollbar-width: thin;
    }
  }

  .count,
  .none {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  /* A fixed height: the sheet does not move under the finger as the search narrows the list. */
  .results {
    height: min(50dvh, 420px);
  }

  .list {
    position: relative;
    height: 100%;
    overflow-y: auto;
    overscroll-behavior: contain;
    border: 1px solid var(--divider);
    border-radius: var(--radius-key);
  }

  .row {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    width: 100%;
    min-height: var(--touch-min);
    padding: var(--space-2) var(--space-3);
    border: 0;
    border-top: 1px solid var(--divider);
    background: transparent;
    color: var(--text);
    font: inherit;
    font-size: var(--size-row);
    line-height: 1.3;
    text-align: start;
    cursor: pointer;
  }

  .row:first-child {
    border-top: 0;
  }

  .text {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }

  .details {
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .check {
    display: inline-flex;
    color: var(--primary);
  }

  @media (hover: hover) {
    .row:hover {
      background: var(--key);
    }
  }

  /* The row Enter picks from the search field. */
  .picker:focus-within .row.active {
    background: var(--key);
    outline: 2px solid var(--primary);
    outline-offset: -2px;
    border-radius: var(--radius-key);
  }
</style>
