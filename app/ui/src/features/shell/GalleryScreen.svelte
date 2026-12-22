<script lang="ts">
  import type { Component } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { initTheme } from '../../lib/design/theme.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { errorMessage } from '../../lib/util/errors';

  interface GalleryModule {
    readonly default: Component;
  }

  interface LoadedGallery {
    readonly name: string;
    readonly component: Component;
  }

  const galleryEntries = Object.entries(
    import.meta.glob<GalleryModule>('../../lib/components/gallery/*.gallery.svelte'),
  ).sort(([first], [second]) => first.localeCompare(second));

  let galleries = $state<LoadedGallery[]>([]);
  let loaded = $state(false);
  let loadError = $state<string | null>(null);
  // The gallery switches the theme through the app's theme store, so it shows the real theme
  // handling (data-theme and color-scheme together), and puts the user's preference back on exit.
  // It never saves: a reload or a closed tab, where the exit does not run, keeps the user's choice.
  const themeStore = initTheme();
  const previousPreference = themeStore.preference;
  const theme = $derived(themeStore.resolved);

  function galleryName(path: string): string {
    const file = path.split('/').pop() ?? path;
    return file.replace(/\.gallery\.svelte$/, '').replace(/-/g, ' ');
  }

  $effect(() => {
    let cancelled = false;

    void Promise.all(
      galleryEntries.map(async ([path, load]) => ({
        name: galleryName(path),
        component: (await load()).default,
      })),
    )
      .then((result) => {
        if (!cancelled) {
          galleries = result;
          loaded = true;
        }
      })
      .catch((error: unknown) => {
        if (!cancelled) {
          loadError = errorMessage(error);
          loaded = true;
        }
      });

    return () => {
      cancelled = true;
    };
  });

  $effect(() => {
    return () => themeStore.setPreference(previousPreference, { persist: false });
  });
</script>

<div class="gallery">
  <ScreenTitle title={t('screen.gallery')}>
    {#snippet action()}
      <Button
        variant="outlined"
        aria-pressed={theme === 'light'}
        onclick={() =>
          themeStore.setPreference(theme === 'dark' ? 'light' : 'dark', { persist: false })}
      >
        {theme === 'dark' ? 'Use light theme' : 'Use dark theme'}
      </Button>
    {/snippet}
  </ScreenTitle>

  {#if loadError !== null}
    <p class="gallery__message">Could not load the galleries: {loadError}</p>
  {:else if !loaded}
    <p class="gallery__message" role="status">Loading galleries…</p>
  {:else if galleries.length === 0}
    <p class="gallery__message">No component galleries found.</p>
  {:else}
    {#each galleries as gallery (gallery.name)}
      {@const Gallery = gallery.component}
      <section class="gallery__section">
        <h2 class="gallery__section-title">{gallery.name}</h2>
        <Gallery />
      </section>
    {/each}
  {/if}
</div>

<style>
  .gallery {
    display: flex;
    flex-direction: column;
    gap: var(--space-6);
  }

  .gallery__section {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    padding: var(--space-5);
    border: 1px solid var(--divider);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .gallery__section-title {
    margin: 0;
    color: var(--text-variant);
    font-family: var(--font-sans);
    font-size: var(--size-subtitle);
    font-weight: 500;
    letter-spacing: 0.04em;
    text-transform: uppercase;
  }

  .gallery__message {
    margin: 0;
    color: var(--text-variant);
    font-family: var(--font-sans);
    font-size: var(--size-body);
  }
</style>
