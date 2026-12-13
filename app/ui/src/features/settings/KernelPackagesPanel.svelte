<script lang="ts">
  import { onDestroy, onMount } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import { t, type MessageKey } from '../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../lib/services/app-hub';
  import { HubError, type HubHttpClient } from '../../lib/services/http';
  import {
    getHubUpdateStatus,
    getKernelPackages,
    kernelPackageAction,
    kernelPackageState,
    startHubUpdate,
  } from '../../lib/services/kernelPackages';
  import type { KernelPackage, KernelPackagesStatus } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';

  // The driver packages of docs/KERNEL_PACKAGES.md on the Settings pages that use them: their
  // state, and the one action that resolves a stuck one. Nothing for a Hub without packages.
  interface Props {
    /** The packages this page shows, in this order. */
    names: string[];
    http?: HubHttpClient;
    /** Polling interval while an install runs. */
    pollMs?: number;
  }

  let { names, http = appHubHttp, pollMs = 3000 }: Props = $props();

  let status = $state<KernelPackagesStatus | null>(null);
  let acting = $state(false);
  // the update this panel started: running, and why it failed
  let updating = $state(false);
  let updateError = $state('');
  let timer: ReturnType<typeof setTimeout> | undefined;
  let destroyed = false;

  const shown = $derived(
    status && status.build
      ? names
          .map((n) => status!.packages.find((p) => p.name === n))
          .filter((p): p is KernelPackage => Boolean(p))
      : [],
  );

  async function load(): Promise<void> {
    clearTimeout(timer);
    try {
      status = await getKernelPackages(http);
    } catch {
      status = null; // an older Hub: no packages
      return;
    }
    if (status.busy && !destroyed) timer = setTimeout(() => void load(), pollMs);
  }

  async function act(run: () => Promise<unknown>): Promise<void> {
    acting = true;
    try {
      await run();
    } catch {
      // the next state shows what happened
    }
    acting = false;
    await load();
  }

  async function update(): Promise<void> {
    acting = true;
    updateError = '';
    try {
      await startHubUpdate(http);
      updating = true;
    } catch (error) {
      updateError = errorMessage(error);
    }
    acting = false;
    if (updating && !destroyed) timer = setTimeout(() => void followUpdate(), pollMs);
  }

  // until the update failed or the restarted Hub answers; a Hub that restarts does not answer
  async function followUpdate(): Promise<void> {
    let state: string | undefined = 'running';
    try {
      const st = await getHubUpdateStatus(http);
      state = st.update_state;
      if (state === 'failed') updateError = st.update_error ?? '';
    } catch (error) {
      // the restart ended the login: asking again would reopen the sign-in each time
      if (error instanceof HubError && error.kind === 'unauthorized') state = undefined;
    }
    if (destroyed) return;
    if (state === 'running' || state === 'restarting') {
      timer = setTimeout(() => void followUpdate(), pollMs);
      return;
    }
    updating = false;
    await load();
  }

  const titleKey = (name: string): MessageKey =>
    name === 'usb-storage' ? 'kpkg.usb_storage' : 'kpkg.usb_wifi';

  function subtitle(pkg: KernelPackage): string {
    const st = status!;
    switch (kernelPackageState(st, pkg)) {
      case 'installing':
        return t('kpkg.installing');
      case 'installed':
        // a refused Remove (a driver of it is loaded)
        return st.failed && st.message.includes(pkg.name)
          ? t('kpkg.installed') + '. ' + t('kpkg.failed', { message: st.message })
          : t('kpkg.installed');
      case 'restart':
        return t('kpkg.restart');
      case 'update':
        if (updating) return t('kpkg.updating');
        return updateError
          ? t('kpkg.update_required') + '. ' + t('kpkg.failed', { message: updateError })
          : t('kpkg.update_required');
      default: {
        let text = pkg.needed
          ? pkg.reason === 'adapter'
            ? t('kpkg.needed_adapter', { driver: pkg.driver ?? '' })
            : t('kpkg.needed_usb_data')
          : t('kpkg.missing');
        if (st.failed && st.message) text += ' ' + t('kpkg.failed', { message: st.message });
        return text;
      }
    }
  }

  onMount(() => void load());
  onDestroy(() => {
    destroyed = true;
    clearTimeout(timer);
  });
</script>

{#if shown.length}
  <SectionLabel label={t('kpkg.title')} id="kpkg-label" />
  <ListGroup labelledby="kpkg-label">
    {#each shown as pkg (pkg.name)}
      {@const state = kernelPackageState(status!, pkg)}
      <ListRow title={t(titleKey(pkg.name))} subtitle={subtitle(pkg)}>
        {#snippet trailing()}
          {#if state === 'update'}
            <Button
              size="small"
              variant="tonal"
              disabled={acting || updating}
              onclick={() => void update()}
            >
              {t('kpkg.update')}
            </Button>
          {:else if state === 'needed' || state === 'missing'}
            <Button
              size="small"
              variant="tonal"
              disabled={acting}
              onclick={() => act(() => kernelPackageAction(http, 'install', pkg.name))}
            >
              {t('kpkg.install')}
            </Button>
          {:else if state === 'installed' && pkg.used === false}
            <Button
              size="small"
              variant="tonal"
              disabled={acting}
              onclick={() => act(() => kernelPackageAction(http, 'remove', pkg.name))}
            >
              {t('kpkg.remove')}
            </Button>
          {/if}
        {/snippet}
      </ListRow>
    {/each}
  </ListGroup>
{/if}
