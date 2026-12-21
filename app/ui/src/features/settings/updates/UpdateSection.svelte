<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { DevBuild } from '../../../lib/services/types';
  import {
    channelChoice,
    channelRequest,
    getDevBuilds,
    isValidToken,
    pickableDevBuilds,
    type ChannelChoice,
  } from '../../../lib/services/update';
  import type { HubUpdate } from '../../update/hub-update.svelte';
  import { buildName, hubMessage } from './hub-state';

  /**
   * The Hub's update channel on the Updates screen (docs/UI_INVENTORY.md 16.14 to 16.16): stable,
   * beta, nightly or a development build, and the token of a private source, which Check and the
   * Hub's update send.
   */
  interface Props {
    update: HubUpdate;
    /** Sent with Check and Install, never stored. */
    token: string;
    http?: Pick<HubHttpClient, 'get' | 'post'>;
  }

  let { update, token = $bindable(), http = appHubHttp }: Props = $props();

  const status = $derived(update.status);
  const devAvailable = $derived(status?.dev_channel_available === true);
  const devAllowed = $derived(status?.dev_channel_allowed === true);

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

<div>
  <SectionLabel label={t('update.channel')} />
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
