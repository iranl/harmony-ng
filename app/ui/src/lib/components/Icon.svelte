<script lang="ts">
  import { PHOSPHOR_VIEWBOX } from '../icons/phosphor';

  interface Props {
    /** The icon's paths (phosphorPaths). */
    paths: readonly string[];
    /** 24 px in rows and bars, 20 px in buttons (docs/UI_DESIGN.md section 14). */
    size?: 20 | 24;
  }

  let { paths, size = 24 }: Props = $props();
</script>

<svg
  class="icon"
  viewBox={PHOSPHOR_VIEWBOX}
  width={size}
  height={size}
  fill="currentColor"
  aria-hidden="true"
  focusable="false"
>
  {#each paths as d, index (index)}
    <path {d} />
  {/each}
</svg>

<style>
  .icon {
    flex: 0 0 auto;
  }
</style>
