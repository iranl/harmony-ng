<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { HubError, type HubHttpClient } from '../../../lib/services/http';
  import type { DevBuild, InstalledBuild } from '../../../lib/services/types';
  import {
    channelChoice,
    channelRequest,
    getDevBuilds,
    isValidToken,
    noWayBackBase,
    pickableDevBuilds,
    type ChannelChoice,
  } from '../../../lib/services/update';
  import { errorMessage } from '../../../lib/util/errors';
  import { isRecord } from '../../../lib/util/guards';
  import type { HubUpdate } from '../../update/hub-update.svelte';
  import { offerMessage, openReleasePage } from '../../update/offer';

  /**
   * The software update part of the Hub page (docs/UI_INVENTORY.md 16.15 to 16.19): the installed
   * version, what the Hub offers, the channel and the development builds, Check and Install.
   */
  interface Props {
    update: HubUpdate;
    /** The update source field has a change not saved yet: Check and Install would use the old. */
    sourcePending: boolean;
    http?: Pick<HubHttpClient, 'get' | 'post'>;
  }

  let { update, sourcePending, http = appHubHttp }: Props = $props();

  const status = $derived(update.status);
  const offer = $derived(update.offer);
  const noWayBack = $derived(noWayBackBase(status));
  const devAvailable = $derived(status?.dev_channel_available === true);
  const devAllowed = $derived(status?.dev_channel_allowed === true);

  let token = $state('');
  let checking = $state(false);
  let confirmChannel = $state<'beta' | 'nightly' | null>(null);
  let builds = $state<DevBuild[] | null>(null);
  let buildsError = $state('');
  let pickedBuild = $state('');
  let confirmBuild = $state(false);

  // The Hub's channel: a primitive, so a read that keeps it does not reset a pick under way.
  const hubChoice = $derived(channelChoice(status));
  // The channel the radio rows show: the Hub's, or "dev" while a build is being picked.
  let choice = $derived<ChannelChoice>(hubChoice);

  // The build list is read when the picker opens; Refresh reads it again.
  $effect(() => {
    if (choice === 'dev' && builds === null) void loadBuilds();
  });

  const tokenError = $derived(isValidToken(token.trim()) ? undefined : t('update.token_invalid'));
  const canInstall = $derived(
    offer !== null && (offer.kind === 'repair' || !offer.releaseUrl) && !update.following,
  );

  function hubMessage(error: unknown): string {
    if (
      error instanceof HubError &&
      isRecord(error.data) &&
      error.data.status === 'auth_required'
    ) {
      return t('update.error_auth');
    }
    return errorMessage(error);
  }

  function buildName(build: Pick<InstalledBuild, 'kind' | 'pr' | 'branch'>): string {
    if (build.kind === 'pr') return t('update.build_pr', { pr: build.pr ?? '' });
    if (build.kind === 'branch') return t('update.build_branch', { branch: build.branch ?? '' });
    return t('update.build_nightly');
  }

  const channelOptions = $derived([
    {
      value: 'stable',
      label: t('update.channel_stable'),
      description: t('update.channel_stable_hint'),
    },
    { value: 'beta', label: t('update.channel_beta'), description: t('update.channel_beta_hint') },
    ...(devAvailable || choice === 'nightly' || choice === 'dev'
      ? (['nightly', 'dev'] as const).map((value) => ({
          value,
          label: t(value === 'nightly' ? 'update.channel_nightly' : 'update.channel_dev'),
          description: devAllowed
            ? t(value === 'nightly' ? 'update.channel_nightly_hint' : 'update.channel_dev_hint')
            : t('update.channel_needs_sign_in'),
          disabled: !devAllowed && choice !== value,
        }))
      : []),
  ]);

  const buildOptions = $derived(
    (builds ?? []).map((build) => ({
      value: build.channel,
      label: build.title ? `${buildName(build)}: ${build.title}` : buildName(build),
      description: [build.version, build.sha?.slice(0, 7)].filter(Boolean).join(' · '),
    })),
  );

  async function check(): Promise<void> {
    checking = true;
    try {
      const result = await update.check(token.trim());
      appSnackbar().show(
        result.update_available
          ? t('update.found', { version: result.remote_version.replace(/^v/, '') })
          : t('update.none_found'),
      );
    } catch (error) {
      appSnackbar().show(t('update.check_failed', { error: hubMessage(error) }));
    } finally {
      checking = false;
    }
  }

  async function changeChannel(value: string): Promise<void> {
    try {
      const request = channelRequest(value);
      if (!request) return;
      await update.setChannel(request);
      appSnackbar().show(t('update.channel_changed'));
    } catch (error) {
      choice = hubChoice;
      appSnackbar().show(t('update.channel_failed', { error: hubMessage(error) }));
    }
  }

  function chooseChannel(value: string | number): void {
    // Back from the build picker to the Hub's channel: a request would clear its last check.
    if (value === hubChoice) return;
    if (value === 'beta' || value === 'nightly') confirmChannel = value;
    else if (value !== 'dev') void changeChannel(String(value));
  }

  async function loadBuilds(): Promise<void> {
    buildsError = '';
    try {
      builds = pickableDevBuilds((await getDevBuilds(http)).builds);
      pickedBuild = builds.find((build) => build.selected)?.channel ?? builds[0]?.channel ?? '';
    } catch (error) {
      // Left unread: the picker reads the list again when it opens again.
      builds = null;
      buildsError = t('update.builds_failed', { error: hubMessage(error) });
    }
  }
</script>

<SectionLabel label={t('update.title')} id="update-label" />
<ListGroup labelledby="update-label">
  <ListRow
    title={t('update.installed')}
    subtitle={status?.build?.dev
      ? t('update.dev_installed', { build: buildName(status.build), commit: status.build.commit })
      : undefined}
    value={status?.current_version ?? ''}
  />
  <ListRow
    title={update.following
      ? t('update.installing')
      : offer
        ? offerMessage(offer)
        : noWayBack
          ? t('update.no_way_back', { base: noWayBack })
          : status?.update_state === 'failed'
            ? t('update.last_failed', { error: status.update_error ?? '' })
            : t('update.none_found')}
  >
    {#snippet trailing()}
      {#if offer && offer.kind !== 'repair' && offer.releaseUrl}
        {@const url = offer.releaseUrl}
        <Button size="small" variant="tonal" onclick={() => openReleasePage(url)}>
          {t('update.release_page')}
        </Button>
      {/if}
    {/snippet}
  </ListRow>
</ListGroup>

<div class="channel">
  <SectionLabel label={t('update.channel')} level={3} />
  <RadioGroup
    label={t('update.channel')}
    options={channelOptions}
    bind:value={choice}
    disabled={update.following}
    onchange={chooseChannel}
  />
</div>

{#if choice === 'dev'}
  <div class="builds">
    {#if buildsError}
      <p class="note">{buildsError}</p>
    {:else if builds === null}
      <p class="note" role="status">{t('app.loading')}</p>
    {:else if builds.length === 0}
      <p class="note">{t('update.builds_none')}</p>
    {:else}
      <RadioGroup label={t('update.builds')} options={buildOptions} bind:value={pickedBuild} />
    {/if}
    <div class="actions">
      <Button variant="text" onclick={() => void loadBuilds()}>{t('update.builds_refresh')}</Button>
      <Button
        variant="tonal"
        disabled={!pickedBuild || update.following}
        onclick={() => (confirmBuild = true)}
      >
        {t('update.builds_choose')}
      </Button>
    </div>
  </div>
{/if}

<div class="token">
  <TextField
    type="password"
    label={t('update.token')}
    hint={t('update.token_hint')}
    error={tokenError}
    autocomplete="off"
    showPasswordLabel={t('actions.show_password')}
    hidePasswordLabel={t('actions.hide_password')}
    bind:value={token}
  />
</div>

{#if sourcePending}
  <p class="note">{t('update.source_pending')}</p>
{/if}
<div class="actions">
  <Button
    variant="tonal"
    loading={checking}
    disabled={sourcePending || Boolean(tokenError) || update.following}
    onclick={() => void check()}
  >
    {t('update.check')}
  </Button>
  {#if canInstall}
    <Button
      disabled={sourcePending || Boolean(tokenError)}
      onclick={() => update.askInstall(token.trim())}
    >
      {t('update.install')}
    </Button>
  {/if}
</div>

<Dialog
  open={confirmChannel !== null}
  title={t(confirmChannel === 'nightly' ? 'update.nightly_title' : 'update.beta_title')}
  message={t(confirmChannel === 'nightly' ? 'update.dev_warning' : 'update.beta_warning')}
  confirmLabel={t(confirmChannel === 'nightly' ? 'update.channel_nightly' : 'update.channel_beta')}
  cancelLabel={t('actions.cancel')}
  destructive
  onconfirm={() => {
    const value = confirmChannel;
    confirmChannel = null;
    if (value) void changeChannel(value);
  }}
  oncancel={() => {
    confirmChannel = null;
    choice = hubChoice;
  }}
/>

<Dialog
  open={confirmBuild}
  title={t('update.dev_title')}
  message={t('update.dev_warning')}
  confirmLabel={t('update.builds_choose')}
  cancelLabel={t('actions.cancel')}
  destructive
  onconfirm={() => {
    confirmBuild = false;
    void changeChannel(pickedBuild);
  }}
  oncancel={() => (confirmBuild = false)}
/>

<style>
  .channel,
  .builds,
  .token {
    margin-top: var(--space-4);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
    margin-top: var(--space-3);
  }

  .note {
    margin: var(--space-3) 0 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.4;
  }
</style>
