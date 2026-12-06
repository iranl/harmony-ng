<script lang="ts">
  import BottomBar, { type NavigationItem } from '../BottomBar.svelte';
  import Button from '../Button.svelte';
  import NavRail from '../NavRail.svelte';
  import TopBar, { type TopBarAction } from '../TopBar.svelte';

  const items: readonly NavigationItem[] = [
    { id: 'remote', label: 'Remote', href: '#/dev/gallery', icon: remoteIcon },
    { id: 'activities', label: 'Activities', href: '#/dev/gallery', icon: activitiesIcon },
    { id: 'devices', label: 'Devices', href: '#/dev/gallery', icon: devicesIcon },
    { id: 'settings', label: 'Settings', href: '#/dev/gallery', icon: settingsIcon },
  ];

  const actions: readonly TopBarAction[] = [
    { id: 'power', label: 'Power', icon: powerIcon, onclick: () => {} },
    { id: 'edit', label: 'Edit', icon: editIcon, onclick: () => {}, disabled: true },
  ];
</script>

<div class="gallery-stack">
  <section class="gallery-block">
    <h3 class="gallery-block__title">Bottom bar, Remote selected</h3>
    <BottomBar {items} selectedId="remote" ariaLabel="Primary" />
  </section>

  <section class="gallery-block">
    <h3 class="gallery-block__title">Bottom bar, Settings selected</h3>
    <BottomBar {items} selectedId="settings" ariaLabel="Primary" />
  </section>

  <section class="gallery-block gallery-block--rail">
    <h3 class="gallery-block__title">Navigation rail, Devices selected</h3>
    <div class="gallery-rail">
      <NavRail {items} selectedId="devices" ariaLabel="Primary" mark={markIcon} />
    </div>
  </section>

  <section class="gallery-block">
    <h3 class="gallery-block__title">Top bar, title and back only</h3>
    <TopBar title="Device" backLabel="Back" onback={() => {}} />
  </section>

  <section class="gallery-block">
    <h3 class="gallery-block__title">Top bar, two actions (one disabled) and a menu</h3>
    <TopBar title="Living room TV" backLabel="Back" onback={() => {}} {actions}>
      {#snippet menu()}
        <Button variant="outlined" aria-label="More actions">More</Button>
      {/snippet}
    </TopBar>
  </section>
</div>

{#snippet remoteIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
    <rect x="6" y="3" width="12" height="18" rx="3" />
    <circle cx="12" cy="8" r="2" />
  </svg>
{/snippet}

{#snippet activitiesIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
    <path d="m13 3-9 11h6l-1 7 9-11h-6l1-7Z" stroke-linejoin="round" />
  </svg>
{/snippet}

{#snippet devicesIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
    <rect x="3" y="4" width="18" height="12" rx="2" />
    <path d="M8 20h8" stroke-linecap="round" />
  </svg>
{/snippet}

{#snippet settingsIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
    <path d="M4 7h9M18 7h2M4 17h2M11 17h9" stroke-linecap="round" />
    <circle cx="15.5" cy="7" r="2" />
    <circle cx="8.5" cy="17" r="2" />
  </svg>
{/snippet}

{#snippet markIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
    <circle cx="12" cy="12" r="8" />
    <circle cx="12" cy="12" r="3" />
  </svg>
{/snippet}

{#snippet powerIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
    <path d="M12 3v9" stroke-linecap="round" />
    <path d="M6.3 6.3a8 8 0 1 0 11.4 0" stroke-linecap="round" />
  </svg>
{/snippet}

{#snippet editIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
    <path d="m4 20 4-1 10-10-3-3L5 16l-1 4Z" stroke-linejoin="round" />
    <path d="m13 7 3 3" />
  </svg>
{/snippet}

<style>
  .gallery-stack {
    display: flex;
    flex-direction: column;
    gap: var(--space-6);
  }

  .gallery-block {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .gallery-block__title {
    margin: 0;
    color: var(--text-variant);
    font-family: var(--font-sans);
    font-size: var(--size-subtitle);
    font-weight: 500;
  }

  .gallery-rail {
    display: flex;
    height: 360px;
    overflow: hidden;
    border: 1px solid var(--divider);
    border-radius: var(--radius-card);
    background: var(--canvas);
  }
</style>
