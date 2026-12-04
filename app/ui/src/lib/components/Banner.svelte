<script lang="ts">
  import { tick } from 'svelte';
  import type { Snippet } from 'svelte';
  import Button from './Button.svelte';

  export type BannerTone = 'info' | 'warning' | 'error';

  interface Props {
    /** Colour and urgency of the strip. Error is announced assertively. */
    tone?: BannerTone;
    /** The standing condition, in the user's language. */
    message: string;
    /** The action that resolves the condition, for example Retry. */
    action?: { label: string; onclick: () => void };
    /** An optional leading icon; it is decorative, the message carries the meaning. */
    icon?: Snippet;
  }

  let { tone = 'info', message, action, icon }: Props = $props();

  const role = $derived(tone === 'error' ? 'alert' : 'status');

  // A live region inserted together with its text is often not announced: keep the empty
  // container in the document first, then let the text change on the next tick.
  let liveMessage = $state('');

  $effect(() => {
    const text = message;
    let cancelled = false;

    void tick().then(() => {
      if (!cancelled) liveMessage = text;
    });

    return () => {
      cancelled = true;
    };
  });
</script>

<div class="banner" data-tone={tone} {role}>
  {#if icon}<span class="icon" aria-hidden="true">{@render icon()}</span>{/if}
  <p class="message">{liveMessage}</p>
  {#if action}
    <div class="action">
      <Button variant="text" onclick={action.onclick}>{action.label}</Button>
    </div>
  {/if}
</div>

<style>
  .banner {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    width: 100%;
    padding: var(--space-3) var(--gutter);
    border-inline-start: 4px solid var(--primary);
    background: color-mix(in srgb, var(--primary) 12%, var(--card));
    color: var(--text);
    font-family: var(--font-sans);
    font-size: var(--size-label);
  }

  .banner[data-tone='warning'] {
    border-inline-start-color: var(--warning);
    background: color-mix(in srgb, var(--warning) 16%, var(--card));
  }

  .banner[data-tone='error'] {
    border-inline-start-color: var(--error);
    background: color-mix(in srgb, var(--error) 16%, var(--card));
  }

  .icon {
    display: inline-flex;
    flex: none;
    color: var(--text-variant);
  }

  .message {
    flex: 1;
    min-width: 0;
    margin: 0;
    line-height: 1.4;
  }

  .action {
    flex: none;
  }
</style>
