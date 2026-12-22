<script lang="ts">
  import moreIcon from '@phosphor-icons/core/assets/regular/dots-three-vertical.svg?raw';
  import Button from '../../../lib/components/Button.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Menu from '../../../lib/components/Menu.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { BT_PAGES, type BtHost, type BtPage, type Device } from '../../../lib/services/types';
  import { allowedPages, hostPages, hostState, linkedDevices, samePages } from './bt-model';
  import BtPagesField from './BtPagesField.svelte';

  /**
   * One paired host (docs/UI_INVENTORY.md 8.05): its state, Connect or Disconnect, the device its
   * keys come from, the pages it gets and Forget.
   */
  interface Props {
    host: BtHost;
    devices: readonly Device[];
    /** The host keys go to when a device names none (docs/API.md 6.1, `host`). */
    isDefault: boolean;
    /** Connects; `pages` when they changed and the host should get them from now on. */
    onconnect: (pages?: BtPage[]) => void;
    ondisconnect: () => void;
    /** Links `deviceId` to the host and unlinks `previous`; '' for either means none. */
    onlink: (deviceId: string, previous: string) => void;
    onforget: () => void;
  }

  let { host, devices, isDefault, onconnect, ondisconnect, onlink, onforget }: Props = $props();

  const moreIconPaths = phosphorPaths(moreIcon);
  const name = $derived(host.name || host.addr);
  const state = $derived(hostState(host));
  const ps3 = $derived(host.profile === 'ps3');
  const allowed = $derived(allowedPages(host));
  const linked = $derived(linkedDevices(host.addr, devices)[0]?.id ?? '');
  // The host's stored pages as a primitive: a pushed status that keeps them (each push is a new
  // host object) does not reset the pages chosen here; one with other pages does.
  const storedPages = $derived(hostPages(host).join(' '));
  let pages = $derived(BT_PAGES.filter((page) => storedPages.split(' ').includes(page)));

  const subtitle = $derived(
    [host.addr, t(`bt.state_${state}`), ps3 ? t('bt.profile_ps3_short') : null]
      .filter(Boolean)
      .join(' · '),
  );

  const deviceOptions = $derived([
    { value: '', label: t('bt.linked_none') },
    ...devices.map((device) => ({ value: device.id, label: device.name })),
  ]);

  /** A connected host gets new pages at once; another one with its next Connect. */
  function setPages(next: BtPage[]): void {
    pages = next;
    if (host.connected) onconnect(next);
  }

  function connect(): void {
    onconnect(samePages(pages, hostPages(host)) ? undefined : pages);
  }
</script>

<ListGroup label={name}>
  <ListRow title={name} {subtitle} badge={isDefault ? t('bt.default_host') : undefined}>
    {#snippet trailing()}
      <Menu
        label={t('bt.more', { name })}
        items={[{ id: 'forget', label: t('bt.forget') }]}
        onselect={onforget}
      >
        {#snippet trigger()}<Icon paths={moreIconPaths} />{/snippet}
      </Menu>
    {/snippet}
  </ListRow>
  <li class="body">
    <SelectField
      label={t('bt.linked_device')}
      options={deviceOptions}
      value={linked}
      onchange={(deviceId) => onlink(deviceId, linked)}
    />
    {#if !ps3}
      <BtPagesField
        {pages}
        {allowed}
        hint={allowed.length < BT_PAGES.length ? t('bt.page_needs_pairing') : undefined}
        onchange={setPages}
      />
    {/if}
    <div>
      {#if host.connected}
        <Button size="small" variant="outlined" onclick={ondisconnect}>{t('bt.disconnect')}</Button>
      {:else}
        <Button size="small" variant="tonal" disabled={state === 'no_key'} onclick={connect}>
          {t('bt.connect')}
        </Button>
      {/if}
    </div>
  </li>
</ListGroup>

<style>
  .body {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    padding: var(--space-3) var(--space-4) var(--space-4);
    border-top: 1px solid var(--divider);
  }
</style>
