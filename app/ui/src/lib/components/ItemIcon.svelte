<script lang="ts">
  import { hasOwnPicture } from '../icons/catalog-match';
  import { uploadedIconVersions } from '../services/customIcons';
  import HubImage from './HubImage.svelte';
  import Icon from './Icon.svelte';

  /**
   * A device's or an activity's icon (issue #1115): the picture the Hub keeps for it (an uploaded
   * icon, or a stock image kept from the Logitech archive), as the remote shows it; otherwise, or
   * when the Hub cannot give it, the app's drawing of its keyword.
   */
  interface Props {
    /** The stored icon: a file name, or a keyword. */
    icon: string | undefined;
    /** The drawing to show without a picture (deviceIconPaths, activityIconPaths). */
    paths: readonly string[];
    size?: 20 | 24;
  }

  let { icon, paths, size = 24 }: Props = $props();

  let failed = $state<string | undefined>();
  const file = $derived(
    icon && hasOwnPicture(icon) && failed !== icon ? icon.split('/').pop()! : null,
  );
  const version = $derived(file ? uploadedIconVersions.get(file) : undefined);
  const picture = $derived(
    file ? `/assets/icons/${encodeURIComponent(file)}${version ? `?v=${version}` : ''}` : null,
  );
</script>

{#if picture}
  <span class="picture">
    <HubImage src={picture} alt="" {size} onerror={() => (failed = icon)} />
  </span>
{:else}
  <Icon {paths} {size} />
{/if}

<style>
  .picture {
    display: inline-grid;
    flex: 0 0 auto;
    place-items: center;
  }

  .picture :global(img) {
    object-fit: contain;
  }
</style>
