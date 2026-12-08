<script lang="ts">
  import type { Snippet } from 'svelte';
  import StatusDot from './StatusDot.svelte';

  export type ScreenTitleStatus = 'live' | 'attention' | 'inactive';

  interface Props {
    title: string;
    subtitle?: string;
    status?: ScreenTitleStatus;
    statusLabel?: string;
    action?: Snippet;
  }

  let { title, subtitle, status = 'inactive', statusLabel, action }: Props = $props();
</script>

<header class="screen-title">
  <div class="titles">
    <h1 class="title" tabindex="-1">{title}</h1>

    {#if subtitle || statusLabel}
      <p class="subtitle">
        {#if statusLabel}
          <StatusDot label={statusLabel} tone={status} />
        {/if}
        {#if subtitle}
          <span class="subtitle-text">{subtitle}</span>
        {/if}
      </p>
    {/if}
  </div>

  {#if action}
    <div class="action">{@render action()}</div>
  {/if}
</header>

<style>
  .screen-title {
    display: flex;
    align-items: flex-start;
    justify-content: space-between;
    gap: var(--space-4);
  }

  .titles {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    min-width: 0;
  }

  .title {
    margin: 0;
    color: var(--text);
    font-family: var(--font-sans);
    font-size: var(--size-screen-title);
    font-weight: 500;
    line-height: 1.2;
    /* A long single word ("Fernbedienung" at 200% text) breaks instead of running off screen. */
    hyphens: auto;
    overflow-wrap: anywhere;
  }

  .subtitle {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    line-height: 1.4;
  }

  .subtitle-text {
    min-width: 0;
  }

  .action {
    flex: 0 0 auto;
  }
</style>
