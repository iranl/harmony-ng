<script lang="ts">
  import type { Snippet } from 'svelte';
  import Button from './Button.svelte';
  import Sheet from './Sheet.svelte';

  /**
   * A sheet holding one small form (an account, a token, a Hub): its fields, the reason the Hub
   * gave for refusing it, and the submit button, which Enter in a field presses.
   */
  interface Props {
    open: boolean;
    title: string;
    /** Accessible name of the close button, in the user's language. */
    closeLabel: string;
    /** A line above the fields saying what the form does. */
    message?: string;
    submitLabel: string;
    busy?: boolean;
    /** Why the last submit failed, shown above the buttons. */
    error?: string | null;
    onsubmit: () => void;
    onclose: () => void;
    children: Snippet;
    /** Buttons before the submit button, such as Test. */
    actions?: Snippet;
  }

  let {
    open,
    title,
    closeLabel,
    message,
    submitLabel,
    busy = false,
    error = null,
    onsubmit,
    onclose,
    children,
    actions,
  }: Props = $props();

  function submit(event: SubmitEvent): void {
    event.preventDefault();
    onsubmit();
  }
</script>

<Sheet {open} {title} {closeLabel} {onclose}>
  <form class="form" onsubmit={submit} novalidate>
    {#if message}
      <p class="message">{message}</p>
    {/if}
    {@render children()}
    {#if error}
      <p class="error" role="alert">{error}</p>
    {/if}
    <div class="buttons">
      {#if actions}{@render actions()}{/if}
      <Button type="submit" loading={busy}>{submitLabel}</Button>
    </div>
  </form>
</Sheet>

<style>
  .form {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .message {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }

  .error {
    margin: 0;
    color: var(--error);
    font-size: var(--size-body);
  }

  .buttons {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-3);
  }
</style>
