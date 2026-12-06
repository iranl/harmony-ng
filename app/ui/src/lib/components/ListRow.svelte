<script lang="ts">
  import type { Snippet } from 'svelte';

  interface Props {
    title: string;
    subtitle?: string;
    leading?: Snippet;
    trailing?: Snippet;
    chevron?: boolean;
    href?: string;
    disabled?: boolean;
    onclick?: (event: MouseEvent) => void;
  }

  let {
    title,
    subtitle,
    leading,
    trailing,
    chevron = false,
    href,
    disabled = false,
    onclick,
  }: Props = $props();

  const clickable = $derived(Boolean(href || onclick));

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

  <span class="text">
    <span class="title">{title}</span>
    {#if subtitle}
      <span class="subtitle">{subtitle}</span>
    {/if}
  </span>

  {#if chevron}
    <span class="chevron" aria-hidden="true"></span>
  {/if}
{/snippet}

<li class="list-row" class:clickable class:inactive={clickable && disabled}>
  {#if href}
    <a
      class="row-action"
      class:disabled
      {href}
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
    <span class="trailing">{@render trailing()}</span>
  {/if}
</li>

<style>
  .list-row {
    display: flex;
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
    flex: 1;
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

  .list-row:has(> .trailing) .row-action {
    padding-right: var(--space-2);
  }

  button.row-action,
  a.row-action {
    cursor: pointer;
    transition: background-color var(--dur-short) var(--ease-standard);
  }

  @media (hover: hover) {
    .list-row.clickable:not(.inactive):hover {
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

  .text {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }

  .title {
    overflow: hidden;
    font-size: var(--size-row);
    line-height: 1.3;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .subtitle {
    overflow: hidden;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    line-height: 1.4;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .trailing {
    flex: 0 0 auto;
    display: inline-flex;
    align-items: center;
    padding-right: var(--space-4);
    color: var(--text-variant);
    font-size: var(--size-label);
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
