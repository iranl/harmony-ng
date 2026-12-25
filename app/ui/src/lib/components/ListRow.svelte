<script lang="ts">
  import type { Snippet } from 'svelte';
  import Badge, { type BadgeProps } from './Badge.svelte';

  interface Props {
    title: string;
    subtitle?: string;
    /** A short label in a pill after the text, part of the row's action: "Admin", "IR". */
    badge?: string;
    /** More pills after `badge`, each lit or not: "Locked", "IR". */
    badges?: readonly BadgeProps[];
    /** A plain value shown before the chevron, part of the row's action. */
    value?: string;
    leading?: Snippet;
    /**
     * A control of its own (a switch, a button): it stays outside the row's action. It is given the
     * id of the row's title, the `context` of a Button whose label does not name the row.
     */
    trailing?: Snippet<[titleId: string]>;
    /**
     * A navigation chevron, inside the row's action. With a `trailing` control it follows that
     * control instead: a click on it then opens the row's `href`, which the row itself names.
     */
    chevron?: boolean;
    href?: string;
    /** `href` leaves the app: it opens in a new tab. */
    external?: boolean;
    disabled?: boolean;
    onclick?: (event: MouseEvent) => void;
  }

  let {
    title,
    subtitle,
    badge,
    badges = [],
    value,
    leading,
    trailing,
    chevron = false,
    href,
    external = false,
    disabled = false,
    onclick,
  }: Props = $props();

  const titleId = $props.id();

  // Svelte drops the white space between the pills of a list: this one keeps them apart in the
  // row's accessible name ("Locked IR", not "LockedIR"). A flex box does not draw it.
  const SPACE = ' ';

  const clickable = $derived(Boolean(href || onclick));
  const hasTrailing = $derived(Boolean(trailing));

  function handleLinkClick(event: MouseEvent): void {
    if (disabled) {
      event.preventDefault();
      event.stopPropagation();
      return;
    }

    onclick?.(event);
  }
</script>

{#snippet content()}
  {#if leading}
    <span class="leading">{@render leading()}</span>
  {/if}

  <span class="main">
    <span class="text">
      <span class="title" id={trailing && titleId}>{title}</span>
      {#if subtitle}
        <span class="subtitle">{subtitle}</span>
      {/if}
    </span>

    {#if badge || badges.length > 0}
      <span class="badges">
        {#if badge}
          <Badge label={badge} />
        {/if}
        {#each badges as pill, index (index)}
          {SPACE}<Badge {...pill} />
        {/each}
      </span>
    {/if}
  </span>

  {#if value}
    <span class="value">{value}</span>
  {/if}

  {#if chevron && !hasTrailing}
    <span class="chevron" aria-hidden="true"></span>
  {/if}
{/snippet}

<li
  class="list-row"
  class:clickable
  class:has-trailing={hasTrailing}
  class:inactive={clickable && disabled}
>
  {#if href}
    <a
      class="row-action"
      class:disabled
      {href}
      target={external ? '_blank' : undefined}
      rel={external ? 'noopener noreferrer' : undefined}
      tabindex={disabled ? -1 : undefined}
      aria-disabled={disabled || undefined}
      onclick={handleLinkClick}
    >
      {@render content()}
    </a>
  {:else if onclick}
    <button type="button" class="row-action" {disabled} {onclick}>
      {@render content()}
    </button>
  {:else}
    <div class="row-action">
      {@render content()}
    </div>
  {/if}

  {#if trailing}
    <span class="trailing">
      {@render trailing(titleId)}
      {#if chevron && href && !disabled}
        <a class="open" {href} aria-hidden="true" tabindex="-1"><span class="chevron"></span></a>
      {:else if chevron}
        <span class="chevron" aria-hidden="true"></span>
      {/if}
    </span>
  {/if}
</li>

<style>
  .list-row {
    display: flex;
    /* A trailing control with no room beside the text (large text) goes under it. */
    flex-wrap: wrap;
    align-items: center;
    width: 100%;
    min-height: var(--row-min);
    margin: 0;
    padding: 0;
    border-top: 1px solid var(--divider);
    background: transparent;
    color: var(--text);
    list-style: none;
  }

  .list-row:first-child {
    border-top: 0;
    border-radius: var(--radius-card) var(--radius-card) 0 0;
  }

  .list-row:last-child {
    border-radius: 0 0 var(--radius-card) var(--radius-card);
  }

  .list-row:only-child {
    border-radius: var(--radius-card);
  }

  .row-action {
    display: flex;
    flex: 1 1 8rem;
    align-items: center;
    gap: var(--space-3);
    min-width: 0;
    min-height: var(--row-min);
    margin: 0;
    padding: var(--space-2) var(--space-4);
    border: 0;
    border-radius: 0;
    background: transparent;
    color: inherit;
    font-family: var(--font-sans);
    font-size: var(--size-body);
    text-align: left;
    text-decoration: none;
  }

  /* With a trailing control the action, not the row, lights up: give it the card's corners. */
  .list-row.has-trailing:first-child .row-action {
    border-top-left-radius: var(--radius-card);
  }

  .list-row.has-trailing:last-child .row-action {
    border-bottom-left-radius: var(--radius-card);
  }

  .list-row:has(> .trailing) .row-action {
    padding-right: var(--space-2);
  }

  button.row-action,
  a.row-action {
    cursor: pointer;
    transition: background-color var(--dur-short) var(--ease-standard);
  }

  @media (hover: hover) {
    /* With a control of its own beside it, only the action lights up: the control is not part
       of the row's click. */
    .list-row.clickable:not(.inactive):not(.has-trailing):hover,
    .list-row.has-trailing button.row-action:not(:disabled):hover,
    .list-row.has-trailing a.row-action:not(.disabled):hover {
      background: var(--key);
    }
  }

  .row-action:disabled,
  .row-action.disabled,
  .list-row.inactive .row-action {
    opacity: 0.38;
    cursor: not-allowed;
  }

  .leading {
    flex: 0 0 auto;
    display: inline-flex;
  }

  /* The text and its pills: pills that leave the text too little room go under it. */
  .main {
    display: flex;
    flex: 1;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-1) var(--space-3);
    min-width: 0;
  }

  .text {
    display: flex;
    flex: 1 1 8rem;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }

  .badges {
    display: inline-flex;
    flex-wrap: wrap;
    gap: var(--space-1);
  }

  /* Rows grow with their text: long names and longer languages wrap (body's overflow-wrap). */
  .title {
    font-size: var(--size-row);
    line-height: 1.3;
  }

  .subtitle {
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    line-height: 1.4;
  }

  .value {
    flex: 0 1 auto;
    max-width: 50%;
    color: var(--text-variant);
    font-size: var(--size-label);
    text-align: right;
  }

  .trailing {
    flex: 0 1 auto;
    display: inline-flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    align-items: center;
    max-width: 100%;
    margin-left: auto;
    padding-right: var(--space-4);
    color: var(--text-variant);
    font-size: var(--size-label);
  }

  /* Room around the chevron, as wide as a finger needs and as high as the row. */
  .open {
    display: inline-grid;
    place-items: center end;
    width: var(--touch-min);
    height: var(--touch-min);
    margin: 0 calc(-1 * var(--space-4)) 0 0;
    padding-right: var(--space-4);
  }

  .chevron {
    flex: 0 0 auto;
    width: 9px;
    height: 9px;
    margin-left: var(--space-1);
    border-right: 2px solid var(--text-variant);
    border-bottom: 2px solid var(--text-variant);
    transform: rotate(-45deg);
  }
</style>
