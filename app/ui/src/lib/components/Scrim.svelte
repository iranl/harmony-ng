<script lang="ts">
  interface Props {
    /** Closes the surface when the scrim is clicked; without it the scrim only dims the page. */
    onclick?: () => void;
  }

  let { onclick }: Props = $props();
</script>

{#if onclick}
  <button type="button" class="scrim" tabindex="-1" aria-hidden="true" {onclick}></button>
{:else}
  <div class="scrim" aria-hidden="true"></div>
{/if}

<style>
  .scrim {
    position: absolute;
    inset: 0;
    margin: 0;
    padding: 0;
    border: 0;
    background: color-mix(in srgb, var(--canvas) 72%, transparent);
    cursor: default;
    animation: scrim-in var(--dur-short) var(--ease-standard);
  }

  @keyframes scrim-in {
    from {
      opacity: 0;
    }

    to {
      opacity: 1;
    }
  }
</style>
