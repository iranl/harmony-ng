<script lang="ts">
  import lockIcon from '@phosphor-icons/core/assets/regular/lock.svg?raw';
  import { tick, untrack, type Snippet } from 'svelte';
  import BottomBar, { type NavigationItem } from '../../lib/components/BottomBar.svelte';
  import BrandMark from '../../lib/components/BrandMark.svelte';
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import NavRail from '../../lib/components/NavRail.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { setScreenStatus } from '../../lib/components/screen-status';
  import Snackbar from '../../lib/components/Snackbar.svelte';
  import { appSnackbar } from '../../lib/components/snackbar.svelte.js';
  import StatusDot from '../../lib/components/StatusDot.svelte';
  import TopBar from '../../lib/components/TopBar.svelte';
  import { homeLayout } from '../../lib/design/home-layout.svelte';
  import { initTheme } from '../../lib/design/theme.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { tabIcons } from '../../lib/icons/tab-icons';
  import { fillPattern } from '../../lib/router/match';
  import { createRouter, setRouterContext } from '../../lib/router/router.svelte';
  import {
    ActivityControl,
    setActivityControl,
    type ActivityHub,
  } from '../../lib/services/activity-control.svelte';
  import { redirects } from '../../lib/router/routes';
  import { refreshAppThemes } from '../../lib/services/app-themes';
  import { pendingPushTarget } from '../../lib/services/rf-status';
  import { appHubHttp, appHubs, appSession, selectAppHub } from '../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import { canChooseHub, type HubsStore } from '../../lib/services/hubs.svelte';
  import { servedByHub } from '../../lib/services/platform';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import { activityBarWindow } from '../remote/wide-window.svelte';
  import SignInCard from '../session/SignInCard.svelte';
  import { appHubUpdate, type HubUpdate } from '../update/hub-update.svelte';
  import UpdateBanner from '../update/UpdateBanner.svelte';
  import UpdateLayer from '../update/UpdateLayer.svelte';
  import ActivityAnnouncer from './ActivityAnnouncer.svelte';
  import ActivityBanner from './ActivityBanner.svelte';
  import ClassicHome from './ClassicHome.svelte';
  import ConnectionBanner from './ConnectionBanner.svelte';
  import { DryRunState } from './dry-run.svelte';
  import DryRunBanner from './DryRunBanner.svelte';
  import { hubChoices, type HubChoice } from './hub-choices';
  import HubMenu from './HubMenu.svelte';
  import { hubStatus } from './hub-status';
  import OutdatedAppDialog from './OutdatedAppDialog.svelte';
  import RfBanners from './RfBanners.svelte';
  import { tabs } from './nav';
  import { setTopBarContext, TopBarSlot } from './top-bar.svelte';
  import { createWindowSize } from './window-size.svelte';

  type ShellHub = ActivityHub &
    Pick<
      HubStore,
      | 'configChanged'
      | 'connectingVisible'
      | 'resyncCount'
      | 'rfStatus'
      | 'snapshot'
      | 'updateState'
      | 'start'
      | 'dispose'
      | 'retry'
      | 'requireSignIn'
    >;
  type ShellSession = Pick<SessionStore, 'status' | 'role' | 'signIn' | 'refresh'>;

  let {
    hub = getHub(),
    session = appSession(),
    dryRun = new DryRunState(appHubHttp),
    // One for the whole app, so a start from any screen shows in the banner over every view.
    activities = new ActivityControl(hub, appHubHttp),
    hubs = appHubs(),
    selectHub = selectAppHub,
    wrapped = !servedByHub(),
    canChoose = canChooseHub(),
    update = appHubUpdate(),
    loadAppThemes = () => refreshAppThemes(appHubHttp, initTheme()),
  }: {
    hub?: ShellHub;
    session?: ShellSession;
    dryRun?: DryRunState;
    activities?: ActivityControl;
    hubs?: Pick<HubsStore, 'active' | 'activeId' | 'hubs'>;
    selectHub?: (id: string | null) => Promise<boolean>;
    /** A wrapped app: no Hub served the page, so the user picks one first. */
    wrapped?: boolean;
    /** Whether this app can talk to another Hub: the Hubs page then needs no sign-in. */
    canChoose?: boolean;
    update?: HubUpdate;
    /** Reads the Hub's app themes into the theme store (a chosen one takes its current colours). */
    loadAppThemes?: () => Promise<void>;
  } = $props();

  const windowSize = createWindowSize();
  const router = createRouter({
    redirects: redirects.map((rule) => {
      if (rule.from !== '/') return rule;
      return {
        ...rule,
        get to() {
          return homeLayout.classic && windowSize.current === 'compact' ? '/activities' : rule.to;
        },
      };
    }),
  });
  // Screens read their parameters from props and reach navigate() and back() through context.
  setRouterContext(router);
  // The control is the shell's for its whole life: a later prop value is not handed down.
  // svelte-ignore state_referenced_locally
  setActivityControl(activities);
  const topBar = new TopBarSlot();
  setTopBarContext(topBar);

  let shellElement = $state<HTMLElement | null>(null);
  // The main column is the shell minus the rail or the bottom bar: the difference keeps the
  // snackbar off them, whatever size the user's text size gives them.
  let shellWidth = $state(0);
  let shellHeight = $state(0);
  let mainWidth = $state(0);
  let mainHeight = $state(0);
  let handledNavigation = 0;
  let firstLoad = true;

  const navigationItems = $derived<NavigationItem[]>(
    tabs.map((tab) => ({
      id: tab.id,
      label: t(tab.labelKey),
      href: tab.href,
      icon: tabIcons[tab.id],
    })),
  );

  // The first run of a wrapped app, or after its Hub was removed: the connect screen, alone.
  const needsHub = $derived(wrapped && hubs.active === null);
  // The Hub and its connection under the top-level screen titles, a link to the Hubs page.
  // With several Hubs, a menu to switch: in the rail, or on this line on a phone.
  const hubName = $derived(hub.snapshot?.hub.hub_name || hubs.active?.name || t('terms.hub'));
  const choices = $derived(
    canChoose && !needsHub ? hubChoices(hubs, wrapped ? null : t('status.this_hub')) : [],
  );
  const hubLine = $derived(hubStatus(hub.connection, hub.connectingVisible, hubName));
  setScreenStatus(() => {
    if (needsHub) return null;
    const status = {
      ...hubLine,
      ...(choices.length > 0 && compact && { menu: hubLineMenu }),
    };
    if (homeLayout.classic && compact && managing === router.navigation.id) {
      return {
        ...status,
        onback: () => {
          managing = null;
          window.scrollTo(0, 0);
        },
      };
    }
    return status;
  });
  // Over the current screen, which comes back once signed in: the route does not change.
  const signInNeeded = $derived(
    !needsHub && (session.status === 'signed-out' || hub.connection === 'unauthorized'),
  );
  // The way out of a Hub one cannot sign in to: the Hubs page asks nothing of the active Hub.
  const signInShown = $derived(
    signInNeeded && !(canChoose && router.route?.name === 'settings-hubs'),
  );

  // The user role gets "Admin only" instead of a page whose calls the Hub would refuse
  // (docs/UI_DESIGN.md 10.3), also when it comes by the page's address.
  const adminOnlyRefused = $derived(router.route?.adminOnly === true && session.role === 'user');
  // Until the account is read, the role is not known: an admin page waits rather than make calls
  // the Hub may refuse. The shell reads the account again once the Hub connects.
  const adminOnlyWaiting = $derived(
    router.route?.adminOnly === true && session.status === 'unknown',
  );
  const lockPaths = phosphorPaths(lockIcon);

  const compact = $derived(windowSize.current === 'compact');
  const expanded = $derived(windowSize.current === 'expanded');
  const wide = $derived(
    !needsHub && (router.route?.wide === true || (expanded && !!router.route?.wide)),
  );
  // The connect screen and the sign-in card stay in the middle of the window.
  const startAligned = $derived(!compact && !needsHub && !signInShown);
  const activeTab = $derived(router.route?.tab ?? '');
  /** The remote itself: its editor has a bar of its own there. */
  const onRemote = $derived(router.route?.name === 'remote');
  const activityBar = activityBarWindow();
  const subPage = $derived(router.route?.subPage === true);
  const title = $derived(
    topBar.content?.title ?? (router.route === null ? '' : t(router.route.titleKey)),
  );

  // What a screen has read is of one Hub: another one starts it anew, or its activities would stay
  // on screen while the new Hub does not answer. Not the Hubs page, which is of no Hub and would
  // lose what its search found.
  const screenHub = $derived(router.route?.name === 'settings-hubs' ? null : hubs.activeId);

  /** A sub-page is about something of the Hub left (a device, a form): its tab opens instead. */
  function pickHub({ id, name, active }: HubChoice): void {
    if (active) return;
    router.leave(async () => {
      if (subPage) await router.navigate(`/${activeTab}`);
      await selectHub(id);
      appSnackbar().show(t('hubs.switched', { name }));
    });
  }

  // Opening management lasts for this visit only. A deep link always keeps its own screen.
  let managing = $state<number | null>(null);
  const classicHome = $derived(
    homeLayout.classic &&
      compact &&
      !needsHub &&
      !signInNeeded &&
      (router.route?.name === 'activities' || router.route?.name === 'devices') &&
      managing !== router.navigation.id,
  );
  const showBottomBar = $derived(compact && !needsHub && !classicHome && !subPage);
  const backTarget = $derived(
    router.route?.parent === undefined
      ? undefined
      : fillPattern(router.route.parent, router.params),
  );

  // The bottom bar and a bar stuck above it (a Save bar): what Tab reaches scrolls clear of both.
  $effect(() => {
    const root = document.documentElement;
    const height = shellHeight - mainHeight + appSnackbar().clearance;
    root.style.setProperty('--shell-scroll-bottom', `${height}px`);
    return () => root.style.removeProperty('--shell-scroll-bottom');
  });

  $effect(() => {
    const stopActivities = untrack(() => {
      router.start();
      hub.start();
      return activities.start();
    });
    return () => {
      stopActivities();
      hub.dispose();
      router.stop();
      windowSize.destroy();
    };
  });

  // The account read already says this Hub wants a sign-in: the store stops saying it is
  // connecting (the banner, the screen status) while its socket is refused.
  $effect(() => {
    if (session.status === 'signed-out') untrack(() => hub.requireSignIn());
  });

  $effect(() => {
    document.title = router.route === null ? t('app.name') : `${title} \u2013 ${t('app.name')}`;
  });

  // The account is read once at start (main.ts). When the Hub was out of reach then, it is read
  // again once the connection is back: Settings and Users and access would stay without it.
  $effect(() => {
    if (hub.connection === 'connected' && session.status === 'unknown') {
      untrack(() => void session.refresh());
    }
  });

  // The Hub's app themes: on every connection, after a resync and once signed in, so a chosen
  // plugin theme follows its update, and one the Hub does not list shows System (the choice stays).
  $effect(() => {
    void hub.resyncCount;
    void session.status;
    if (hub.connection === 'connected') untrack(() => void loadAppThemes());
  });

  function focusHeading(): void {
    shellElement?.querySelector<HTMLElement>('h1')?.focus({ preventScroll: true });
  }

  // An activity that starts, runs or stops, or a Hub that is lost, replaces controls, and on the
  // Remote tab the whole screen: when the focused one goes, the heading takes the focus.
  let lastFocused: Element | null = null;
  const activityView = $derived(
    [activities.transitioning, activities.phase, activities.currentId].join(),
  );
  $effect(() => {
    void activityView;
    void tick().then(() => {
      const lost = lastFocused?.isConnected === false && document.activeElement === document.body;
      if (lost) focusHeading();
    });
  });

  // The sign-in card replacing the screen (signed out, or the session ran out), and the screen
  // coming back once signed in, move the focus to the new heading, as a route change does.
  let signInWasShown: boolean | undefined;
  $effect(() => {
    const shown = signInShown;
    const changed = signInWasShown !== undefined && shown !== signInWasShown;
    signInWasShown = shown;
    if (changed) focusHeading();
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
    // Another tab of the same screen: the focus stays on the tab that was picked.
    if (navigation.keepFocus) return;

    focusHeading();
    window.scrollTo(0, navigation.kind === 'pop' ? (navigation.scroll ?? 0) : 0);
  });
</script>

<div
  class="shell"
  class:shell--rail={!compact}
  class:shell--stacked={compact}
  bind:this={shellElement}
  onfocusin={(event) => (lastFocused = event.target as Element)}
  bind:offsetWidth={shellWidth}
  bind:offsetHeight={shellHeight}
>
  {#if !compact && !needsHub}
    <NavRail
      items={navigationItems}
      selectedId={activeTab}
      ariaLabel={t('nav.primary')}
      mark={markIcon}
      header={choices.length > 0 ? railMenu : undefined}
    />
  {/if}

  <div class="shell__main" bind:offsetWidth={mainWidth} bind:offsetHeight={mainHeight}>
    {#if subPage && router.route && !needsHub}
      <TopBar
        {title}
        backLabel={t('actions.back')}
        onback={() => router.back(backTarget)}
        actions={topBar.content?.actions}
        menu={topBar.content?.menu}
      />
    {/if}
    <!-- The bottom bar sticks to the bottom too: what sticks in a screen (a Save bar) stays above it. -->
    <main
      class="shell__content"
      class:shell__content--start={startAligned}
      style:--shell-bottom-inset="{shellHeight - mainHeight}px"
    >
      {#if !needsHub}
        <ConnectionBanner {hub} status={hubLine.label} />
        <ActivityAnnouncer control={activities} />
        <DryRunBanner
          {hub}
          {dryRun}
          canTurnOff={session.role === 'admin'}
          onturnedoff={focusHeading}
        />
        <RfBanners
          hidePending={classicHome}
          {hub}
          canPush={session.role === 'admin'}
          unsaved={router.pushHeld}
        />
        <UpdateBanner
          {hub}
          {update}
          canInstall={session.role === 'admin'}
          onopen={() => void router.navigate('/settings/updates')}
        />
        {#if !signInNeeded}
          <!-- Only on Remote: where the user configures, a tap would change what someone watches. -->
          <ActivityBanner
            hideSwitcher={!onRemote || !activityBar.current}
            control={activities}
            canRepair={session.role === 'admin'}
            details={!onRemote}
            wide={expanded || wide}
            shortTimer={!expanded}
          />
        {/if}
      {/if}
      <div
        class="shell__frame"
        class:shell__frame--wide={wide}
        class:shell__frame--start={startAligned}
      >
        {#key screenHub}{@render screen()}{/key}
      </div>
    </main>
  </div>

  {#if showBottomBar}
    <BottomBar items={navigationItems} selectedId={activeTab} ariaLabel={t('nav.primary')} />
  {/if}
</div>

<UpdateLayer {hub} {update} />

{#if wrapped && !needsHub}
  <OutdatedAppDialog {hub} http={appHubHttp} />
{/if}

<Dialog
  open={router.leavePending}
  destructive
  title={t('unsaved.title')}
  message={t('unsaved.message')}
  confirmLabel={t('unsaved.discard')}
  cancelLabel={t('unsaved.keep_editing')}
  onconfirm={() => router.confirmLeave()}
  oncancel={() => router.cancelLeave()}
/>

<!-- A bar at the end of a page rests on the content's bottom padding (.shell__content). -->
<Snackbar
  dismissLabel={t('actions.close')}
  --snackbar-inset-left="{shellWidth - mainWidth}px"
  --snackbar-inset-bottom="{shellHeight - mainHeight}px"
  --snackbar-bar-rest="var(--space-5)"
/>

{#snippet screen()}
  {#if needsHub}
    <!-- Only the wrapped apps ever show it: the web app does not load it. -->
    {#await import('../settings/hubs/ConnectScreen.svelte') then { default: ConnectScreen }}
      <ConnectScreen />
    {/await}
  {:else if signInShown}
    <SignInCard {session} hubsHref={canChoose ? '#/settings/hubs' : undefined} />
  {:else if adminOnlyRefused}
    <!-- No button: admin pages are sub-pages, whose top bar has Back. -->
    <EmptyState message={t('access.admin_only_page')}>
      {#snippet icon()}<Icon paths={lockPaths} />{/snippet}
    </EmptyState>
  {:else if router.status === 'error'}
    <div class="shell__state">
      <ScreenTitle title={t('nav.route_error')} />
      <Button onclick={() => void router.retry()}>{t('actions.retry')}</Button>
    </div>
  {:else if classicHome}
    <ClassicHome
      name={hub.snapshot?.hub.hub_name || hubs.active?.name || t('terms.hub')}
      pending={hub.connection === 'connected' && pendingPushTarget(hub.rfStatus) !== null}
      devices={activeTab === 'devices'}
      canEdit={session.role !== 'user'}
      manage={() => {
        managing = router.navigation.id;
        window.scrollTo(0, 0);
      }}
    />
  {:else if router.component && !adminOnlyWaiting}
    {@const Screen = router.component}
    <Screen params={router.params} />
  {:else}
    <p class="shell__status" role="status">{t('app.loading')}</p>
  {/if}
{/snippet}

{#snippet markIcon()}<BrandMark />{/snippet}

{#snippet hubMenu(content: Snippet)}
  <HubMenu {choices} onpick={pickHub} onmanage={() => void router.navigate('/settings/hubs')}>
    {@render content()}
  </HubMenu>
{/snippet}

{#snippet railMenu()}{@render hubMenu(railName)}{/snippet}
{#snippet railName()}<span class="shell__hub-name">{hubName}</span>{/snippet}
{#snippet hubLineMenu()}{@render hubMenu(hubLineStatus)}{/snippet}
{#snippet hubLineStatus()}<StatusDot label={hubLine.label} tone={hubLine.tone} />{/snippet}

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

  .shell__hub-name {
    font-size: var(--size-caption);
    hyphens: auto;
    overflow-wrap: anywhere;
  }

  .shell {
    min-height: 100dvh;
    background: var(--shell-background, var(--canvas));
  }

  .shell--rail {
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

  /* A column, so the banners and the screen keep apart. */
  .shell__content {
    display: flex;
    flex: 1 1 auto;
    flex-direction: column;
    gap: var(--space-4);
    width: 100%;
    padding: var(--space-5) var(--gutter);
  }

  /* The room a very wide window has left goes to the end: the page stays near the rail. */
  .shell__content--start {
    max-width: calc(var(--page-wide) + 2 * var(--gutter));
    margin-inline-start: clamp(0px, (100% - var(--page-wide)) / 2 - var(--gutter), var(--space-7));
  }

  .shell__frame {
    width: 100%;
    max-width: var(--page);
    margin-inline: auto;
  }

  .shell__frame--wide {
    max-width: var(--page-wide);
  }

  /* A narrow page starts where a wide one does: titles keep their place from page to page. */
  .shell__frame--start {
    margin-inline-start: 0;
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
