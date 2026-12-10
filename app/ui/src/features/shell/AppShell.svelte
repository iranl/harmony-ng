<script lang="ts">
  import { untrack, type Snippet } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import BottomBar, { type NavigationItem } from '../../lib/components/BottomBar.svelte';
  import Button from '../../lib/components/Button.svelte';
  import NavRail from '../../lib/components/NavRail.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import TopBar from '../../lib/components/TopBar.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { fillPattern } from '../../lib/router/match';
  import { createRouter, setRouterContext } from '../../lib/router/router.svelte';
  import type { TabId } from '../../lib/router/routes';
  import { getHub, type HubConnectionState, type HubStore } from '../../lib/services/hub.svelte';
  import { tabs } from './nav';
  import { createWindowSize } from './window-size.svelte';

  type ShellHub = Pick<HubStore, 'connection' | 'start' | 'dispose' | 'retry'>;

  let { hub = getHub() }: { hub?: ShellHub } = $props();

  const router = createRouter();
  // Screens read their parameters from props and reach navigate() and back() through context.
  setRouterContext(router);
  const windowSize = createWindowSize();
  let shellElement = $state<HTMLElement | null>(null);
  let handledNavigation = 0;
  let firstLoad = true;

  const tabIcons: Record<TabId, Snippet> = {
    remote: remoteIcon,
    activities: activitiesIcon,
    devices: devicesIcon,
    settings: settingsIcon,
  };

  const navigationItems = $derived<NavigationItem[]>(
    tabs.map((tab) => ({
      id: tab.id,
      label: t(tab.labelKey),
      href: tab.href,
      icon: tabIcons[tab.id],
    })),
  );

  interface ConnectionBanner {
    tone: 'error' | 'warning';
    messageKey: 'errors.hub_unreachable' | 'errors.hub_sign_in';
    retry: boolean;
  }

  // One entry per connection state: a new state fails the type check until the shell says what
  // it shows for it. Unauthorized gets a standing banner until the sign-in card arrives.
  const connectionBanners: Record<HubConnectionState, ConnectionBanner | null> = {
    connecting: null,
    connected: null,
    unreachable: { tone: 'error', messageKey: 'errors.hub_unreachable', retry: true },
    unauthorized: { tone: 'warning', messageKey: 'errors.hub_sign_in', retry: false },
  };

  const connectionBanner = $derived(connectionBanners[hub.connection]);

  const expanded = $derived(windowSize.current === 'expanded');
  const compact = $derived(windowSize.current === 'compact');
  const activeTab = $derived(router.route?.tab ?? '');
  const subPage = $derived(router.route?.subPage === true);
  const showBottomBar = $derived(!(compact && subPage));
  const backTarget = $derived(
    router.route?.parent === undefined
      ? undefined
      : fillPattern(router.route.parent, router.params),
  );

  $effect(() => {
    untrack(() => {
      router.start();
      hub.start();
    });
    return () => {
      hub.dispose();
      router.stop();
      windowSize.destroy();
    };
  });

  $effect(() => {
    const route = router.route;
    document.title =
      route === null ? t('app.name') : `${t(route.titleKey)} \u2013 ${t('app.name')}`;
  });

  // A route change is announced by moving the focus to the new screen heading, then the
  // content starts at the top. Browser Back keeps the scroll position the page had before.
  $effect(() => {
    const navigation = router.navigation;
    const status = router.status;

    if (status === 'error') {
      // A first route that failed to load still counts as the first load: once Retry brings
      // the screen, it gets the focus and the scroll reset like any other navigation.
      firstLoad = false;
      return;
    }
    if (status !== 'ready' && status !== 'not-found') {
      return;
    }
    if (navigation.id === handledNavigation) {
      return;
    }
    handledNavigation = navigation.id;
    if (firstLoad) {
      firstLoad = false;
      return;
    }

    const heading = shellElement?.querySelector<HTMLElement>('h1');
    heading?.focus({ preventScroll: true });
    window.scrollTo(0, navigation.kind === 'pop' ? (navigation.scroll ?? 0) : 0);
  });
</script>

<div
  class="shell"
  class:shell--expanded={expanded}
  class:shell--stacked={!expanded}
  bind:this={shellElement}
>
  {#if expanded}
    <NavRail
      items={navigationItems}
      selectedId={activeTab}
      ariaLabel={t('nav.primary')}
      mark={markIcon}
    />
  {/if}

  <div class="shell__main">
    {#if subPage && router.route}
      <TopBar
        title={t(router.route.titleKey)}
        backLabel={t('actions.back')}
        onback={() => router.back(backTarget)}
      />
    {/if}
    <main class="shell__content">
      {#if connectionBanner}
        <Banner
          tone={connectionBanner.tone}
          message={t(connectionBanner.messageKey)}
          action={connectionBanner.retry
            ? { label: t('actions.retry'), onclick: () => hub.retry() }
            : undefined}
        />
      {/if}
      <div class="shell__frame">
        {@render screen()}
      </div>
    </main>
  </div>

  {#if !expanded && showBottomBar}
    <BottomBar items={navigationItems} selectedId={activeTab} ariaLabel={t('nav.primary')} />
  {/if}
</div>

{#snippet screen()}
  {#if router.status === 'error'}
    <div class="shell__state">
      <ScreenTitle title={t('nav.route_error')} />
      <Button onclick={() => void router.retry()}>{t('actions.retry')}</Button>
    </div>
  {:else if router.component}
    {@const Screen = router.component}
    <Screen params={router.params} />
  {:else}
    <p class="shell__status" role="status">{t('app.loading')}</p>
  {/if}
{/snippet}

{#snippet remoteIcon()}
  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8">
    <rect x="6" y="3" width="12" height="18" rx="3" />
    <circle cx="12" cy="8" r="2" />
    <path d="M9.5 15h5" stroke-linecap="round" />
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
    <path d="M8 20h8M12 16v4" stroke-linecap="round" />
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
    <path d="M12 4v5M12 15v5M4 12h5M15 12h5" stroke-linecap="round" />
  </svg>
{/snippet}

<style>
  :global(html),
  :global(body) {
    height: 100%;
  }

  :global(body) {
    margin: 0;
    background: var(--canvas);
    color: var(--text);
    font-family: var(--font-sans);
  }

  .shell {
    min-height: 100dvh;
    background: var(--canvas);
  }

  .shell--expanded {
    display: flex;
    align-items: stretch;
  }

  .shell--stacked {
    display: flex;
    flex-direction: column;
  }

  .shell__main {
    display: flex;
    flex: 1 1 auto;
    flex-direction: column;
    min-width: 0;
  }

  .shell__content {
    flex: 1 1 auto;
    width: 100%;
    padding: var(--space-5) var(--gutter);
  }

  .shell__frame {
    width: 100%;
    max-width: 720px;
    margin-inline: auto;
  }

  .shell__status,
  .shell__state {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }

  .shell__state {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: var(--space-4);
  }
</style>
