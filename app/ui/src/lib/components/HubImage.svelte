<script lang="ts">
  import { appHubHttp } from '../services/app-hub';
  import { hubImages, type HubImageHttp } from '../services/hub-images';

  /**
   * An image the Hub serves. On the Hub's own page, a plain `<img>`. With another Hub, the image is
   * read through its client (services/hub-images.ts) while it is on screen, and let go after.
   */
  interface Props {
    /** A path of the Hub, or an address on it. */
    src: string;
    alt: string;
    /** Width and height, in pixels. */
    size: number;
    http?: HubImageHttp;
    /** The image could not be shown. */
    onerror?: () => void;
  }

  let { src, alt, size, http = appHubHttp, onerror }: Props = $props();

  /** Keeps the place empty, without the alternative text, until the image is there. */
  const BLANK = 'data:image/gif;base64,R0lGODlhAQABAAAAACH5BAEKAAEALAAAAAABAAEAAAICTAEAOw==';

  const ownPage = $derived(http.baseUrl === '');
  let onScreen = $state(typeof IntersectionObserver === 'undefined');
  let image = $state.raw<string | undefined>(BLANK);

  function watch(node: HTMLElement) {
    if (typeof IntersectionObserver === 'undefined') return;
    const observer = new IntersectionObserver((entries) => {
      onScreen = entries.at(-1)!.isIntersecting;
    });
    observer.observe(node);
    return () => observer.disconnect();
  }

  $effect(() => {
    if (ownPage || !onScreen) return;
    const controller = new AbortController();
    const { signal } = controller;
    hubImages.load(http, src, signal).then(
      (read) => {
        if (!signal.aborted) image = read;
      },
      () => {
        if (signal.aborted) return;
        image = undefined;
        onerror?.();
      },
    );
    return () => {
      controller.abort();
      image = BLANK;
    };
  });
</script>

{#if ownPage}
  <img {src} {alt} width={size} height={size} loading="lazy" decoding="async" {onerror} />
{:else}
  <img src={image} {alt} width={size} height={size} decoding="async" {onerror} {@attach watch} />
{/if}

<style>
  img {
    object-fit: contain;
  }
</style>
