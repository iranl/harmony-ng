<script lang="ts">
  let { text }: { text: string } = $props();
</script>

<p class="placeholder-note">{text}</p>

<style>
  .placeholder-note {
    margin: 0;
    color: var(--text-variant);
    font-family: var(--font-sans);
    font-size: var(--size-body);
    line-height: 1.5;
  }
</style>
