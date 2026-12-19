<script lang="ts">
  import copyIcon from '@phosphor-icons/core/assets/regular/copy.svg?raw';
  import { phosphorPaths } from '../icons/phosphor';
  import Button from './Button.svelte';
  import { copyText } from './clipboard';
  import Icon from './Icon.svelte';
  import { appSnackbar } from './snackbar.svelte.js';

  /**
   * Text to read or copy as it is: a command output, a YAML example. It keeps its line breaks and
   * scrolls instead of growing past `maxHeight`; a keyboard user can focus it to scroll.
   */
  interface Props {
    /** The block's accessible name. */
    label: string;
    text: string;
    /** A Copy button and the snackbar texts that say how it went. */
    copy?: { label: string; done: string; failed: string };
    /** Long lines wrap; off for aligned output such as `ifconfig`, which then scrolls sideways. */
    wrap?: boolean;
  }

  let { label, text, copy, wrap = true }: Props = $props();

  const copyPaths = phosphorPaths(copyIcon);

  async function copyToClipboard(): Promise<void> {
    if (!copy) return;
    appSnackbar().show((await copyText(text)) ? copy.done : copy.failed);
  }
</script>

<div class="code-block">
  <!-- A scrolling region: keyboard users reach it to scroll the text. -->
  <!-- svelte-ignore a11y_no_noninteractive_tabindex -->
  <pre dir="ltr" class:wrap tabindex="0" aria-label={label}>{text}</pre>
  {#if copy}
    <div class="actions">
      <Button size="small" variant="text" onclick={() => void copyToClipboard()}>
        <Icon paths={copyPaths} />
        {copy.label}
      </Button>
    </div>
  {/if}
</div>

<style>
  .code-block {
    margin-top: var(--space-3);
  }

  pre {
    max-height: 24rem;
    margin: 0;
    padding: var(--space-3);
    overflow: auto;
    border-radius: var(--radius-key);
    background: var(--key);
    color: var(--text);
    font-family: var(--font-mono);
    font-size: var(--size-caption);
    line-height: 1.5;
    white-space: pre;
  }

  pre.wrap {
    white-space: pre-wrap;
    overflow-wrap: anywhere;
  }

  pre:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
    margin-top: var(--space-1);
  }
</style>
