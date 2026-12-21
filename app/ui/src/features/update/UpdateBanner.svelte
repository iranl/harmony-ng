<script lang="ts">
  import Banner from '../../lib/components/Banner.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import { offerMessage, openReleasePage } from './offer';
  import type { HubUpdate } from './hub-update.svelte';

  /**
   * The new-version banner (docs/UI_INVENTORY.md 2.2.04): what the Hub offers, with a way to the
   * Updates screen for an admin, else the release page of a version that installs with the release
   * bundle only. A new version can be put aside until a newer one comes; a failed kernel write
   * cannot.
   */
  interface Props {
    hub: Pick<HubStore, 'connection'>;
    update: HubUpdate;
    /** Installing is a settings change: admins only (docs/UI_DESIGN.md 10.3). */
    canInstall: boolean;
    /** Opens the Updates screen. */
    onopen: () => void;
  }

  let { hub, update, canInstall, onopen }: Props = $props();

  const offer = $derived(update.bannerOffer);
  // An admin updates from the Updates screen, in order; the others can read the release notes.
  const action = $derived.by(() => {
    if (!offer) return undefined;
    if (canInstall) return { label: t('updates.see'), onclick: onopen };
    if (offer.kind !== 'repair' && offer.releaseUrl) {
      const url = offer.releaseUrl;
      return { label: t('update.release_page'), onclick: () => openReleasePage(url) };
    }
    return undefined;
  });
</script>

<!-- Out of reach or during an update, the Hub's offer is not current. -->
{#if offer && hub.connection === 'connected' && !update.following}
  <Banner
    tone={offer.kind === 'repair' ? 'warning' : 'info'}
    message={offerMessage(offer)}
    {action}
    dismiss={offer.kind === 'repair'
      ? undefined
      : { label: t('update.dismiss'), onclick: () => update.dismiss() }}
  />
{/if}
