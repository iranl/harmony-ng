<script lang="ts">
  import { untrack } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Progress from '../../lib/components/Progress.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { catalogPicture, uploadItemPicture } from '../../lib/icons/catalog-apply';
  import { catalogMatch, type MatchItem } from '../../lib/icons/catalog-match';
  import { loadOnlineCatalog, type OnlineIconItem } from '../../lib/icons/onlineCatalog';
  import { appHubHttp, appSession } from '../../lib/services/app-hub';
  import { getCustomIconLimits } from '../../lib/services/customIcons';
  import type { HubHttpClient } from '../../lib/services/http';
  import { errorMessage } from '../../lib/util/errors';

  /**
   * "Match from catalog" (issue #1115): for the devices or activities without a picture of their
   * own, the image the online catalog has for their brand or name. Each one ticked is uploaded to
   * the Hub as the item's icon, so the app and the remotes show the same picture. Nothing happens
   * before the user applies: the sheet only reads the catalog and its images.
   */
  interface Props {
    open: boolean;
    kind: 'device' | 'activity';
    items: ReadonlyArray<MatchItem & { id: string }>;
    /** Stores the uploaded file as the item's icon. */
    save: (id: string, filename: string) => Promise<void>;
    onclose: () => void;
    http?: HubHttpClient;
  }

  let { open, kind, items, save, onclose, http = appHubHttp }: Props = $props();

  interface Found {
    id: string;
    name: string;
    entry: OnlineIconItem;
    picture: string | null;
    failed: boolean;
    chosen: boolean;
  }

  let loading = $state(false);
  let error = $state('');
  let found = $state<Found[]>([]);
  let applying = $state(false);
  let applyError = $state('');

  const allowProxy = $derived(
    appSession().status === 'open' ||
      (appSession().status === 'signed-in' && appSession().role === 'admin'),
  );
  const chosen = $derived(found.filter((each) => each.chosen && each.picture));

  async function search(signal: AbortSignal): Promise<void> {
    loading = true;
    error = '';
    found = [];
    try {
      const [{ items: catalog }, limits] = await Promise.all([
        loadOnlineCatalog({ signal }),
        getCustomIconLimits(http),
      ]);
      if (signal.aborted) return;
      const list = untrack(() => items).flatMap((item) => {
        const entry = catalogMatch(item, catalog);
        return entry
          ? [{ id: item.id, name: item.name, entry, picture: null, failed: false, chosen: true }]
          : [];
      });
      found = list;
      loading = false;
      // The previews are what is uploaded: made one at a time, as the Hub's limit allows.
      for (const each of found) {
        try {
          each.picture = await catalogPicture(each.entry, http, {
            allowProxy,
            maxBytes: limits.max_icon_bytes,
            signal,
          });
        } catch {
          if (signal.aborted) return;
          each.failed = true;
          each.chosen = false;
        }
      }
    } catch (failure) {
      if (!signal.aborted) error = errorMessage(failure);
    } finally {
      if (!signal.aborted) loading = false;
    }
  }

  $effect(() => {
    if (!open) return;
    const controller = new AbortController();
    void search(controller.signal);
    return () => controller.abort();
  });

  async function apply(): Promise<void> {
    applying = true;
    applyError = '';
    const failures: string[] = [];
    const left: string[] = [];
    for (const each of chosen) {
      try {
        const filename = await uploadItemPicture(http, kind, each.id, each.picture!);
        await save(each.id, filename);
      } catch (failure) {
        failures.push(`${each.name}: ${errorMessage(failure)}`);
        left.push(each.id);
      }
    }
    applying = false;
    if (failures.length === 0) {
      onclose();
      return;
    }
    // The ones saved are done: the list keeps those that failed, for another try.
    found = found.filter((each) => left.includes(each.id));
    applyError = t('icons.match_failed', { count: failures.length, error: failures.join('; ') });
  }
</script>

<Sheet {open} title={t('icons.match_title')} closeLabel={t('actions.close')} {onclose}>
  <div class="match">
    <p class="intro">{t('icons.match_intro')}</p>
    {#if loading}
      <Progress label={t('icons.online_loading')} />
    {:else if error}
      <Banner
        tone="error"
        message={t('icons.online_error', { error })}
        action={{
          label: t('actions.retry'),
          onclick: () => {
            const controller = new AbortController();
            void search(controller.signal);
          },
        }}
      />
    {:else if found.length === 0}
      <EmptyState message={t('icons.match_none')} />
    {:else}
      <ul class="list">
        {#each found as each (each.id)}
          <li>
            <label>
              <input
                type="checkbox"
                bind:checked={each.chosen}
                disabled={!each.picture || applying}
              />
              <span class="frame">
                {#if each.picture}
                  <img src={each.picture} alt="" width="32" height="32" />
                {:else if !each.failed}
                  <span class="wait" aria-hidden="true"></span>
                {/if}
              </span>
              <span class="text">
                <span class="name">{each.name}</span>
                <span class="from">
                  {each.failed
                    ? t('icons.match_unreadable', { name: each.entry.name })
                    : each.entry.name}
                </span>
              </span>
            </label>
          </li>
        {/each}
      </ul>
      {#if applyError}
        <Banner tone="error" message={applyError} />
      {/if}
      <Button
        variant="filled"
        loading={applying}
        disabled={chosen.length === 0}
        onclick={() => void apply()}
      >
        {t('icons.match_apply', { count: chosen.length })}
      </Button>
    {/if}
  </div>
</Sheet>

<style>
  .match {
    display: flex;
    flex-direction: column;
    gap: 12px;
  }

  .intro {
    margin: 0;
    color: var(--text-variant);
  }

  .list {
    display: flex;
    flex-direction: column;
    gap: 4px;
    margin: 0;
    padding: 0;
    list-style: none;
  }

  label {
    display: flex;
    align-items: center;
    gap: 12px;
    min-height: 48px;
    cursor: pointer;
  }

  /* On a dark square, as the remote's screen shows it (IconChoiceGrid). */
  .frame {
    display: grid;
    flex: 0 0 auto;
    place-items: center;
    width: 40px;
    height: 40px;
    border-radius: var(--radius-chip);
    background: var(--nav);
  }

  :global([data-theme='light']) .frame {
    background: var(--inverse);
  }

  .frame img {
    object-fit: contain;
  }

  .wait {
    width: 16px;
    height: 16px;
    border: 2px solid var(--text-variant);
    border-top-color: transparent;
    border-radius: 50%;
    animation: spin 1s linear infinite;
  }

  @keyframes spin {
    to {
      transform: rotate(360deg);
    }
  }

  @media (prefers-reduced-motion: reduce) {
    .wait {
      animation: none;
    }
  }

  .text {
    display: flex;
    flex-direction: column;
    min-width: 0;
  }

  .from {
    color: var(--text-variant);
    font-size: 0.875rem;
  }
</style>
