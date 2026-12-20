<script lang="ts">
  import moreIcon from '@phosphor-icons/core/assets/regular/dots-three-vertical.svg?raw';
  import hubIcon from '@phosphor-icons/core/assets/regular/hard-drive.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Menu from '../../../lib/components/Menu.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { appHubs, removeAppHub, selectAppHub } from '../../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import { HubScan, type FoundHub } from '../../../lib/services/hub-scan.svelte';
  import { canChooseHub, type HubsStore, type SavedHub } from '../../../lib/services/hubs.svelte';
  import { nativeShell, servedByHub } from '../../../lib/services/platform';
  import type { HubFormDeps, SavedHubResult } from './saved-hub-form';
  import HubSheet from './HubSheet.svelte';
  import ScanSection from './ScanSection.svelte';

  /**
   * The Hubs this app knows (docs/UI_DESIGN.md 7.6 Hubs, docs/UI_INVENTORY.md 17.01 to 17.04):
   * the active one marked, connect, add, edit, delete, and the network scan. A page a Hub served
   * talks only to that Hub (canChooseHub): it shows that Hub alone.
   */
  interface Props {
    hubs?: HubFormDeps['hubs'] & Pick<HubsStore, 'activeId'>;
    hub?: Pick<HubStore, 'snapshot'>;
    canChoose?: boolean;
    select?: (id: string | null) => Promise<boolean>;
    remove?: (id: string) => Promise<boolean>;
    scan?: HubScan;
  }

  let {
    hubs = appHubs(),
    hub = getHub(),
    canChoose = canChooseHub(),
    select = selectAppHub,
    remove = removeAppHub,
    scan = new HubScan(),
  }: Props = $props();

  const hubPaths = phosphorPaths(hubIcon);
  const plusPaths = phosphorPaths(plusIcon);
  const morePaths = phosphorPaths(moreIcon);
  // The wrapped apps have no page Hub: the bundle is their own.
  const pageHub = servedByHub();

  let sheetOpen = $state(false);
  let editing = $state<SavedHub | null>(null);
  let found = $state<{ name: string; address: string } | undefined>(undefined);
  let deleting = $state<SavedHub | null>(null);

  function openSheet(hubToEdit: SavedHub | null, from?: FoundHub): void {
    editing = hubToEdit;
    found = from && { name: from.name ?? '', address: from.url };
    sheetOpen = true;
  }

  function saved({ hub: savedHub, oldLoginKept }: SavedHubResult): void {
    sheetOpen = false;
    appSnackbar().show(t(editing ? 'hubs.saved' : 'hubs.added', { name: savedHub.name }));
    if (oldLoginKept) appSnackbar().show(t('hubs.token_kept'));
  }

  async function connect(id: string | null, name: string): Promise<void> {
    await select(id);
    appSnackbar().show(t('hubs.switched', { name }));
  }

  async function forget(): Promise<void> {
    const gone = deleting;
    deleting = null;
    if (!gone) return;
    const revoked = await remove(gone.id);
    appSnackbar().show(
      t(revoked ? 'hubs.deleted' : 'hubs.deleted_token_kept', { name: gone.name }),
    );
  }

  const host = (url: string) => new URL(url).host;
  // The snapshot is the active Hub's: it names the page's Hub only while that one is active.
  const pageName = $derived(
    (hubs.activeId === null && hub.snapshot?.hub.hub_name) || t('status.this_hub'),
  );
</script>

<SectionLabel label={t('hubs.title')} id="hubs-label" />
<ListGroup labelledby="hubs-label">
  {#if pageHub}
    <ListRow
      title={pageName}
      subtitle={t('hubs.this_hub_detail', { host: globalThis.location?.host ?? '' })}
      badge={hubs.activeId === null ? t('hubs.active') : undefined}
      onclick={hubs.activeId === null ? undefined : () => void connect(null, pageName)}
    >
      {#snippet leading()}{@render tile(hubPaths)}{/snippet}
    </ListRow>
  {/if}
  {#if canChoose}
    {#each hubs.hubs as saved (saved.id)}
      <ListRow
        title={saved.name}
        subtitle={host(saved.url)}
        badge={hubs.activeId === saved.id ? t('hubs.active') : undefined}
        onclick={hubs.activeId === saved.id ? undefined : () => void connect(saved.id, saved.name)}
      >
        {#snippet leading()}{@render tile(hubPaths)}{/snippet}
        {#snippet trailing()}
          <Menu
            label={t('hubs.actions', { name: saved.name })}
            items={[
              { id: 'edit', label: t('hubs.edit') },
              { id: 'delete', label: t('actions.delete') },
            ]}
            onselect={(id) => (id === 'edit' ? openSheet(saved) : (deleting = saved))}
          >
            {#snippet trigger()}<Icon paths={morePaths} />{/snippet}
          </Menu>
        {/snippet}
      </ListRow>
    {/each}
    <ListRow title={t('hubs.add')} subtitle={t('hubs.add_detail')} onclick={() => openSheet(null)}>
      {#snippet leading()}{@render tile(plusPaths)}{/snippet}
    </ListRow>
  {/if}
</ListGroup>

{#if !canChoose}
  <p class="note">{t('hubs.web_only')}</p>
{:else if nativeShell() === null}
  <ScanSection saved={hubs.hubs} {scan} onadd={(hubFound) => openSheet(null, hubFound)} />
{/if}

<HubSheet
  open={sheetOpen}
  {editing}
  initial={found}
  deps={{ hubs }}
  onsaved={saved}
  onclose={() => (sheetOpen = false)}
/>

<Dialog
  open={deleting !== null}
  destructive
  title={t('hubs.delete_title', { name: deleting?.name ?? '' })}
  message={t('hubs.delete_message')}
  confirmLabel={t('actions.delete')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void forget()}
  oncancel={() => (deleting = null)}
/>

{#snippet tile(paths: readonly string[])}
  <IconTile>
    {#snippet icon()}<Icon {paths} />{/snippet}
  </IconTile>
{/snippet}

<style>
  .note {
    margin: var(--space-4) 0 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }
</style>
