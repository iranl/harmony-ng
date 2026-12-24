<script lang="ts">
  import closeIcon from '@phosphor-icons/core/assets/regular/x.svg?raw';
  import type { Snippet } from 'svelte';
  import { phosphorPaths } from '../icons/phosphor';
  import Button from './Button.svelte';
  import Icon from './Icon.svelte';
  import IconButton from './IconButton.svelte';

  export type BannerTone = 'info' | 'warning' | 'error';

  interface Props {
    /** Colour and urgency of the strip. Error is announced assertively. */
    tone?: BannerTone;
    /** The standing condition, in the user's language. */
    message: string;
    /** The action that resolves the condition, for example Retry; `busy` while it runs. */
    action?: { label: string; onclick: () => void; busy?: boolean };
    /** A close button for a condition the user may put aside, named by `label`. */
    dismiss?: { label: string; onclick: () => void };
    /** An optional leading icon; it is decorative, the message carries the meaning. */
    icon?: Snippet;
  }

  let { tone = 'info', message, action, dismiss, icon }: Props = $props();

  const closePaths = phosphorPaths(closeIcon);

  const role = $derived(tone === 'error' ? 'alert' : 'status');

  // A live region inserted together with its text is often not announced. tick() resolves in the
  // same task, before anything is drawn, so wait for a rendered frame: the empty region is then
  // in the accessibility tree when the text arrives.
  let liveMessage = $state('');

  $effect(() => {
    const text = message;
    let frame = requestAnimationFrame(() => {
      frame = requestAnimationFrame(() => (liveMessage = text));
    });

    return () => cancelAnimationFrame(frame);
  });
</script>

<!-- Only the message is the live region: alert and status are atomic, so a role on the whole
     strip would read the action's label too. -->
<div class="banner" data-tone={tone}>
  {#if icon}<span class="icon" aria-hidden="true">{@render icon()}</span>{/if}
  <p class="message" {role}>{liveMessage}</p>
  {#if action || dismiss}
    <div class="controls">
      {#if action}
        <Button variant="text" loading={action.busy} onclick={action.onclick}>
          {action.label}
        </Button>
      {/if}
      {#if dismiss}
        <IconButton variant="ghost" aria-label={dismiss.label} onclick={dismiss.onclick}>
          {#snippet icon()}<Icon paths={closePaths} />{/snippet}
        </IconButton>
      {/if}
    </div>
  {/if}
</div>

<style>
  .banner {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-1) var(--space-3);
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

  /* Narrower than this, the controls go below it, together. */
  .message {
    flex: 1 1 10rem;
    min-width: 0;
    margin: 0;
    line-height: 1.4;
    overflow-wrap: anywhere;
  }

  .controls {
    display: flex;
    flex: none;
    flex-wrap: wrap;
    align-items: center;
    justify-content: flex-end;
    gap: var(--space-1) var(--space-3);
    max-width: 100%;
    margin-inline-start: auto;
  }
</style>
