<script lang="ts">
  import { untrack } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { HubStore } from '../../lib/services/hub.svelte';
  import type { DryRunState } from './dry-run.svelte';

  interface Props {
    hub: Pick<HubStore, 'connection' | 'configChanged' | 'resyncCount'>;
    dryRun: DryRunState;
    /** Turning it off is a settings change: admins only (docs/UI_DESIGN.md 10.3). */
    canTurnOff: boolean;
    /** Called once the dry run is off: the banner and its button are gone. */
    onturnedoff: () => void;
  }

  let { hub, dryRun, canTurnOff, onturnedoff }: Props = $props();

  // Read on every connection (start, reconnect after a restart, another Hub) and after a resync:
  // the Hub sends no event for a daemon started with --dry-run.
  $effect(() => {
    void hub.resyncCount;
    if (hub.connection === 'connected') untrack(() => void dryRun.read());
  });

  // Turning it on or off writes settings.json, and the Hub reports the file.
  $effect(() => {
    if (hub.configChanged?.files.includes('settings')) untrack(() => void dryRun.read());
  });

  async function turnOff(): Promise<void> {
    if (await dryRun.turnOff()) onturnedoff();
  }
</script>

<!-- While the Hub is out of reach its state is not known: the connection banner says so. -->
{#if hub.connection === 'connected' && dryRun.active}
  <Banner
    tone="warning"
    message={t(dryRun.failed ? 'dry_run.turn_off_failed' : 'dry_run.banner')}
    action={canTurnOff
      ? { label: t('dry_run.turn_off'), onclick: () => void turnOff() }
      : undefined}
  />
{/if}
