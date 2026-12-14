<script lang="ts">
  import { tabIcons } from '../../icons/tab-icons';
  import BottomBar, { type NavigationItem } from '../BottomBar.svelte';
  import Button from '../Button.svelte';
  import NavRail from '../NavRail.svelte';
  import TopBar, { type TopBarAction } from '../TopBar.svelte';
  import WizardSteps from '../WizardSteps.svelte';

  const items: readonly NavigationItem[] = [
    { id: 'remote', label: 'Remote', href: '#/dev/gallery', icon: tabIcons.remote },
    { id: 'activities', label: 'Activities', href: '#/dev/gallery', icon: tabIcons.activities },
    { id: 'devices', label: 'Devices', href: '#/dev/gallery', icon: tabIcons.devices },
    { id: 'settings', label: 'Settings', href: '#/dev/gallery', icon: tabIcons.settings },
  ];

  const actions: readonly TopBarAction[] = [
    { id: 'power', label: 'Power', icon: powerIcon, onclick: () => {} },
    { id: 'edit', label: 'Edit', icon: editIcon, onclick: () => {}, disabled: true },
  ];

  const wizardSteps = ['Name', 'Devices', 'Inputs', 'Steps', 'Review'].map((label) => ({
    id: label.toLowerCase(),
    label,
  }));
  let wizardStep = $state(1);
</script>

<div class="gallery-stack">
  <section class="gallery-block">
    <h3 class="gallery-block__title">Wizard steps, the later ones not reached yet</h3>
    <WizardSteps
      label="Steps"
      counter={`Step ${wizardStep + 1} of ${wizardSteps.length}`}
      steps={wizardSteps}
      current={wizardStep}
      reachable={1}
      onselect={(index) => (wizardStep = index)}
    />
  </section>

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
