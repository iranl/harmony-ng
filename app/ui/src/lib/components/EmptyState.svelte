<script lang="ts">
  import type { Snippet } from 'svelte';

  interface Props {
    icon?: Snippet;
    message: string;
    action?: Snippet;
  }

  let { icon, message, action }: Props = $props();
</script>

<div class="empty-state">
  {#if icon}
    <span class="icon" aria-hidden="true">{@render icon()}</span>
  {/if}

  <p class="message">{message}</p>

  {#if action}
    <div class="action">{@render action()}</div>
  {/if}
</div>

<style>
  .empty-state {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-4);
    padding: var(--space-6) var(--space-4);
    text-align: center;
  }

  .icon {
    display: inline-grid;
    place-items: center;
    width: 48px;
    height: 48px;
    border-radius: var(--radius-key);
    background: var(--key);
    color: var(--text-variant);
  }

  .icon :global(svg) {
    width: 24px;
    height: 24px;
  }

  .message {
    max-width: 36ch;
    margin: 0;
    color: var(--text);
    font-size: var(--size-card-title);
    font-weight: 500;
    line-height: 1.3;
  }

  .action {
    display: inline-flex;
  }
</style>
