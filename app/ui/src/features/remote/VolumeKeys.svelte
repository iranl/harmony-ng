<script lang="ts">
  import { t } from '../../lib/i18n/index.svelte';
  import type { KeySnippet } from './Dpad.svelte';
  import type { RemoteKey } from './keys';
  import type { BlockKey } from './web-layout';

  /** The volume keys, under the arrows (docs/UI_DESIGN.md 7.3). */
  interface Props {
    block: Record<BlockKey, RemoteKey>;
    key: KeySnippet;
  }

  let { block, key }: Props = $props();
</script>

<div class="volume" role="group" aria-label={t('remote.volume_overline')}>
  {#each ['volumeDown', 'mute', 'volumeUp'] as const as role (role)}
    {@render key(block[role], undefined, { kind: 'key', role })}
  {/each}
</div>

<style>
  .volume {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: var(--space-2);
  }
</style>
