<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import {
    SignInError,
    type SessionStore,
    type SignInFailure,
  } from '../../lib/services/session.svelte';

  /** The sign-in card of docs/UI_DESIGN.md 7.7: a wrong password is an inline error. */
  let { session }: { session: Pick<SessionStore, 'signIn'> } = $props();

  let username = $state('');
  let password = $state('');
  let busy = $state(false);
  let failure = $state<SignInFailure | null>(null);

  function failureText(value: SignInFailure): string {
    switch (value.reason) {
      case 'invalid':
        return t('session.invalid');
      case 'locked':
        return t('session.locked', { count: value.retryAfter });
      case 'unreachable':
        return t('session.unreachable');
      case 'failed':
        return t('errors.generic', { error: value.message });
    }
  }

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
    {#if failure}
      <p class="sign-in__error" role="alert">{failureText(failure)}</p>
    {/if}
    <Button type="submit" loading={busy}>{t('session.submit')}</Button>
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

  .sign-in__error {
    margin: 0;
    color: var(--error);
    font-size: var(--size-body);
  }
</style>
