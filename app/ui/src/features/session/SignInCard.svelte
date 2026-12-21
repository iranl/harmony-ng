<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { AuthProvider } from '../../lib/services/types';
  import {
    SignInError,
    type SessionStore,
    type SignInFailure,
  } from '../../lib/services/session.svelte';
  import { failureText } from './sign-in-failure';

  /** The sign-in card of docs/UI_DESIGN.md 7.7: a wrong password is an inline error. */
  interface Props {
    /** `providers` and `ssoFailure`: the single sign-on buttons and a refused sign-on. */
    session: Pick<SessionStore, 'signIn'> & Partial<Pick<SessionStore, 'providers' | 'ssoFailure'>>;
    /** The Hubs page, in an app that can talk to another Hub instead of signing in to this one. */
    hubsHref?: string;
  }

  let { session, hubsHref }: Props = $props();

  let username = $state('');
  let password = $state('');
  let busy = $state(false);
  let failure = $state<SignInFailure | null>(null);
  let providers = $state<AuthProvider[]>([]);
  const shownFailure = $derived(failure ?? session.ssoFailure ?? null);

  $effect(() => {
    void session.providers?.().then((list) => (providers = list));
  });

  async function submit(event: SubmitEvent): Promise<void> {
    event.preventDefault();
    // A second submit while busy never comes here: Button ignores clicks while loading, and
    // Enter in a field submits through that button.
    busy = true;
    failure = null;
    try {
      await session.signIn(username.trim(), password);
    } catch (error) {
      failure =
        error instanceof SignInError ? error.failure : { reason: 'failed', message: String(error) };
      password = '';
    } finally {
      busy = false;
    }
  }
</script>

<section class="sign-in">
  <ScreenTitle title={t('session.title')} subtitle={t('errors.hub_sign_in')} />
  <form class="sign-in__form" onsubmit={submit}>
    <TextField
      label={t('session.username')}
      name="username"
      autocomplete="username"
      autocapitalize="none"
      spellcheck="false"
      required
      bind:value={username}
    />
    <TextField
      label={t('session.password')}
      type="password"
      name="password"
      autocomplete="current-password"
      required
      showPasswordLabel={t('actions.show_password')}
      hidePasswordLabel={t('actions.hide_password')}
      bind:value={password}
    />
    {#if shownFailure}
      <p class="sign-in__error" role="alert">{failureText(shownFailure)}</p>
    {/if}
    <Button type="submit" loading={busy}>{t('session.submit')}</Button>
    {#if providers.length > 0}
      <p class="sign-in__or">{t('session.or')}</p>
      {#each providers as provider (provider.id)}
        <!-- ui=app: the Hub sends the browser back to this app, not to the legacy web UI -->
        <Button variant="outlined" href={`${provider.login_url}?ui=app`}>
          {provider.label || t('session.sso_default')}
        </Button>
      {/each}
    {/if}
    {#if hubsHref}
      <Button variant="text" href={hubsHref}>{t('settings.hubs')}</Button>
    {/if}
  </form>
</section>

<style>
  .sign-in {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    max-width: 420px;
    margin: var(--space-6) auto 0;
    padding: var(--space-5);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .sign-in__form {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .sign-in__or {
    margin: 0;
    text-align: center;
    color: var(--text-variant);
    font-size: var(--size-body);
  }

  .sign-in__error {
    margin: 0;
    color: var(--error);
    font-size: var(--size-body);
  }
</style>
