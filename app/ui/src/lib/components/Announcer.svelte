<script lang="ts">
  /**
   * Text for screen readers only, said politely each time it changes (docs/UI_DESIGN.md 12). Keep
   * it mounted with an empty message: a live region that arrives with its text is often not read.
   */
  let { message }: { message: string } = $props();
</script>

<p class="announcer" aria-live="polite">{message}</p>

<style>
  .announcer {
    position: absolute;
    width: 1px;
    height: 1px;
    margin: 0;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }
</style>
