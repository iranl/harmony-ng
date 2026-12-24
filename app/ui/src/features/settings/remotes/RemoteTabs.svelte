<script lang="ts" module>
  /** The Bluetooth remote's tab, whose map has a page of its own. */
  export const BT_TAB = 'b25';
</script>

<script lang="ts">
  import SegmentedTabs from '../../../lib/components/SegmentedTabs.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { getRouter } from '../../../lib/router/router.svelte';
  import type { HubStore } from '../../../lib/services/hub.svelte';
  import { isRemote, rfSlots, slotKind } from '../../../lib/services/rf-status';
  import type { RfSlot, RfStatus } from '../../../lib/services/types';
  import { hasAddress } from '../bluetooth/bt-model';
  import { OFF_ID } from './binding-source';
  import { buttonsPath } from './remote-page';
  import { remoteName } from './slot-summary';

  /**
   * One tab per paired remote (docs/UI_DESIGN.md 7.6), each on the activity shown. Back leaves the
   * remotes, whatever tabs were opened.
   */
  interface Props {
    /** The slot shown, or {@link BT_TAB}. */
    selected: string;
    activityId: string;
    status: RfStatus | null;
    btStatus: HubStore['btStatus'] | undefined;
    /** The remotes' settings are shown, not their keys. */
    settings?: boolean;
    /** Id of the panel of each tab, where the page has one. */
    panelId?: (tab: string) => string;
  }

  let { selected, activityId, status, btStatus, settings = false, panelId }: Props = $props();

  const router = getRouter();
  /** The slot of the address keeps its tab without a remote: its map can be set up before. */
  const slots = $derived(
    rfSlots(status).filter((slot) => isRemote(slot) || String(slot.slot) === selected),
  );
  const shortName = (slot: RfSlot) => remoteName(slot).replace(/^Harmony /, '');
  function label(slot: RfSlot): string {
    const place = t('rf.slot', { slot: slot.slot });
    if (!isRemote(slot)) return place;
    const name = shortName(slot);
    const alone = slots.filter((other) => isRemote(other) && shortName(other) === name).length < 2;
    return alone ? name : `${name} · ${place}`;
  }
  const tabs = $derived([
    ...slots.map((slot) => ({ id: String(slot.slot), label: label(slot) })),
    ...(selected === BT_TAB || hasAddress(btStatus?.remote?.addr)
      ? [{ id: BT_TAB, label: t('screen.bt_remote') }]
      : []),
  ]);

  function pathOf(tab: string): string {
    const slot = slots.find((each) => String(each.slot) === tab);
    const itsSettings = settings && slot && slotKind(slot) === 'screen';
    if (itsSettings || (!slot && activityId === OFF_ID)) return `/settings/remotes/${tab}`;
    return buttonsPath(tab, activityId);
  }

  function open(tab: string): void {
    if (tab === selected) return;
    void router.navigate(pathOf(tab), {
      replace: true,
      // The Bluetooth remote's is another screen: its tabs are not these.
      keepFocus: tab !== BT_TAB && selected !== BT_TAB,
    });
  }
</script>

{#if tabs.length > 1 || selected !== BT_TAB}
  <div class="tabs" class:apart={selected === BT_TAB}>
    <SegmentedTabs
      id="remote"
      label={t('rf.remotes')}
      segments={tabs}
      {selected}
      onselect={open}
      {panelId}
    />
  </div>
{/if}

<style>
  /* Seven remotes at most: they wrap on a phone rather than hide past its edge. */
  .tabs :global(.segmented-tabs) {
    flex-wrap: wrap;
    border-radius: calc(var(--touch-min) / 2 + var(--space-1));
  }

  /* The Bluetooth remote's page has no toolbar around its tabs. */
  .apart {
    margin-block-end: var(--space-4);
  }
</style>
