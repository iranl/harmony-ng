<script lang="ts">
  import type { Snippet } from 'svelte';
  import { getScreenStatus } from './screen-status';
  import { t } from '../i18n/index.svelte';
  import TopBar from './TopBar.svelte';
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

  const readShared = getScreenStatus();
  // The shell's status (the Hub's connection, docs/UI_DESIGN.md 6.2), unless the screen has its own.
  const shared = $derived(subtitle || statusLabel ? null : readShared());
</script>

{#if shared?.onback}
  <TopBar {title} backLabel={t('actions.back')} onback={shared.onback} menu={action} />
{:else}
  <header class="screen-title">
    <div class="titles">
      <h1 class="title" tabindex="-1">{title}</h1>

      {#if shared}
        {#if shared.menu}
          {@render shared.menu()}
        {:else}
          <p class="subtitle">
            <a class="status-link" href={shared.href}>
              <StatusDot label={shared.label} tone={shared.tone} />
            </a>
          </p>
        {/if}
      {:else if subtitle || statusLabel}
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
{/if}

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
    /* A long single word breaks (body's overflow-wrap) with a hyphen where the language allows. */
    hyphens: auto;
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

  .status-link {
    border-radius: var(--radius-chip);
    color: inherit;
    text-decoration: none;
  }

  .status-link:hover :global(.word) {
    text-decoration: underline;
  }

  .status-link:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  .subtitle-text {
    min-width: 0;
  }

  .action {
    flex: 0 0 auto;
  }
</style>
