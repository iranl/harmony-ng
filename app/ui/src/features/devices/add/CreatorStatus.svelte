<script lang="ts">
  import type { CreatorRequest } from './request.svelte';

  /** What a creator's last test or save said, or why it failed. */
  let { request }: { request: Pick<CreatorRequest, 'done' | 'error'> } = $props();
</script>

<p class="status" class:error={request.error !== ''} role="status">
  {request.error || request.done}
</p>

<style>
  .status {
    margin: 0;
    min-height: 1.25rem;
    font-size: var(--size-subtitle);
    color: var(--text-variant);
  }

  .error {
    color: var(--error);
  }
</style>
