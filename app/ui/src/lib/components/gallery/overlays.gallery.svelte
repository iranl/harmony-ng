<script lang="ts">
  import Banner from '../Banner.svelte';
  import Button from '../Button.svelte';
  import Dialog from '../Dialog.svelte';
  import Menu from '../Menu.svelte';
  import SegmentedTabs from '../SegmentedTabs.svelte';
  import Sheet from '../Sheet.svelte';
  import Snackbar from '../Snackbar.svelte';
  import { SnackbarService } from '../snackbar.svelte.js';

  const snackbarService = new SnackbarService();

  let sheetOpen = $state(false);
  let confirmOpen = $state(false);
  let destructiveOpen = $state(false);
  let alertOpen = $state(false);
  let filter = $state('all');
  let lastMenuPick = $state('Nothing picked yet.');

  const filterSegments = [
    { id: 'all', label: 'All' },
    { id: 'running', label: 'Running' },
    { id: 'stopped', label: 'Stopped' },
  ];

  const menuItems = [
    { id: 'rename', label: 'Rename activity' },
    { id: 'duplicate', label: 'Duplicate activity', disabled: true },
    { id: 'delete', label: 'Delete activity' },
  ];

  function pickMenuItem(id: string): void {
    lastMenuPick = `Picked: ${id}.`;
  }

  function showInfoSnackbar(): void {
    snackbarService.show('Activity started.');
  }

  function showActionSnackbar(): void {
    snackbarService.show('Could not reach the Hub.', {
      action: {
        label: 'Retry',
        onclick: () => snackbarService.show('Retrying.'),
      },
    });
  }
</script>

<main>
  <h1>Overlays and feedback</h1>

  <section>
    <h2>Sheet</h2>
    <Button variant="tonal" onclick={() => (sheetOpen = true)}>Open sheet</Button>
    <Sheet
      open={sheetOpen}
      title="Activity options"
      closeLabel="Close"
      onclose={() => (sheetOpen = false)}
    >
      <p>
        A sheet rises from the bottom on compact windows and becomes a centred card from 840 px.
      </p>
      <p>It closes on Escape, on the scrim and when the parent sets open to false.</p>
      <!-- The dialog opens beside the sheet: the newest focus trap owns the focus. -->
      <Button variant="power" onclick={() => (destructiveOpen = true)}>Delete device</Button>
    </Sheet>
  </section>

  <section>
    <h2>Dialog</h2>
    <Button variant="tonal" onclick={() => (confirmOpen = true)}>Ask a question</Button>
    <Button variant="tonal" onclick={() => (destructiveOpen = true)}>Delete something</Button>
    <Button variant="tonal" onclick={() => (alertOpen = true)}>Show an alert</Button>

    <Dialog
      open={confirmOpen}
      title="Leave without saving?"
      message="The changes to this activity will be lost."
      confirmLabel="Leave"
      cancelLabel="Stay"
      onconfirm={() => (confirmOpen = false)}
      oncancel={() => (confirmOpen = false)}
    />

    <Dialog
      open={destructiveOpen}
      destructive
      title="Delete TV Living?"
      message="It is used by 2 activities."
      confirmLabel="Delete"
      cancelLabel="Cancel"
      onconfirm={() => (destructiveOpen = false)}
      oncancel={() => (destructiveOpen = false)}
    />

    <Dialog
      open={alertOpen}
      variant="alert"
      title="Update failed"
      message="The Hub did not answer. Try again in a moment."
      confirmLabel="OK"
      onconfirm={() => (alertOpen = false)}
      oncancel={() => (alertOpen = false)}
    />
  </section>

  <section>
    <h2>Menu</h2>
    <p>{lastMenuPick}</p>
    <Menu label="Activity actions" items={menuItems} onselect={pickMenuItem}>
      {#snippet trigger()}<span>More</span>{/snippet}
    </Menu>
  </section>

  <section>
    <h2>Snackbar</h2>
    <Button variant="tonal" onclick={showInfoSnackbar}>Show information</Button>
    <Button variant="tonal" onclick={showActionSnackbar}>Show error with action</Button>
    <Snackbar service={snackbarService} dismissLabel="Dismiss" />
  </section>

  <section>
    <h2>Banner</h2>
    <Banner tone="info" message="An update is ready to install." />
    <Banner tone="warning" message="Dry run is on: nothing is sent to the devices." />
    <Banner
      tone="error"
      message="Hub unreachable. Check that it is on the same network."
      action={{ label: 'Retry', onclick: () => {} }}
    />
  </section>

  <section>
    <h2>Segmented tabs</h2>
    <SegmentedTabs
      label="Activity filter"
      segments={filterSegments}
      selected={filter}
      onselect={(id) => (filter = id)}
    />
    <p>Selected: {filter}.</p>
  </section>
</main>

<style>
  main {
    display: flex;
    flex-direction: column;
    gap: var(--space-6);
    max-width: 720px;
    padding: var(--space-5) var(--gutter) var(--space-7);
    font-family: var(--font-sans);
    color: var(--text);
    background: var(--canvas);
  }

  h1 {
    margin: 0;
    font-size: var(--size-screen-title);
    font-weight: 500;
  }

  h2 {
    margin: 0 0 var(--space-3);
    font-size: var(--size-label);
    font-weight: 500;
    color: var(--primary);
  }

  section {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: var(--space-3);
  }
</style>
