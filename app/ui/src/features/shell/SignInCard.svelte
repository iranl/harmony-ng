<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { SignInError } from '../../lib/services/auth';
  import type { WindowsAccounts, AccountChoice } from '../../lib/platform/windows-accounts';
  import { forgetHubOrigin } from '../../lib/platform/shell-hub';
  import { onDestroy, untrack } from 'svelte';

  /**
   * The sign-in card shown in place of the screen while the Hub refuses the app (docs/UI_DESIGN.md
   * 7.7). A wrong password is an inline error. On success the Hub store reconnects with the new
   * token and the shell shows the screen again.
   */
  interface Props {
    signIn: (username: string, password: string, choice?: AccountChoice) => Promise<void>;
    windows?: WindowsAccounts;
    notice?: string | null;
    /** The Hub's name, when known. */
    hubName?: string;
    pickPassword?: () => Promise<[string, string] | null>;
  }

  let { signIn, hubName, windows, notice, pickPassword }: Props = $props();
  const selected = $derived(windows?.selected);
  let help = $state(false);
  let copy = $state('');
  let username = $state(untrack(() => (windows || pickPassword ? 'admin' : '')));
  let password = $state('');
  let busy = $state(false);
  let passwordField = $state(0);
  let error = $state<string | null>(null);

  async function autofill() {
    if (!pickPassword || busy) return;
    const request = pickPassword;
    const selectedHub = hubName;
    busy = true;
    error = null;
    try {
      const selected = await request();
      if (selected?.[1] && request === pickPassword && selectedHub === hubName && mounted) {
        username = selected[0] || username;
        password = selected[1];
      }
    } catch {
      error = t('auth.autofill_unavailable');
    } finally {
      busy = false;
    }
  }

  function messageFor(failure: unknown): string {
    if (failure instanceof SignInError) {
      switch (failure.reason) {
        case 'invalid':
          return t('auth.invalid');
        case 'locked':
          return t('auth.locked', { count: Math.max(1, Math.ceil(failure.retryAfter ?? 2)) });
        case 'unreachable':
          return t('auth.unreachable');
        default:
          return t('auth.failed', { error: failure.message });
      }
    }
    return t('auth.failed', {
      error: failure instanceof Error ? failure.message : String(failure),
    });
  }

  let mounted = true;
  onDestroy(() => {
    mounted = false;
    username = '';
    password = '';
  });

  async function copyUrl(local = false): Promise<void> {
    const target = selected;
    if (!target || windows?.selected !== target) return;
    const value = local ? target.hubUri : target.autoFill;
    if (!value) return;
    try {
      await navigator.clipboard.writeText(value);
      if (mounted && target === windows?.selected)
        copy = local ? 'Hub URL copied' : 'AutoFill URL copied';
    } catch {
      if (mounted && target === windows?.selected)
        copy = local
          ? 'Clipboard unavailable. Retry in Setup.'
          : 'Select and copy the URL shown above.';
    }
  }
  async function chooseHub(): Promise<void> {
    username = '';
    password = '';
    await windows?.cancel();
    forgetHubOrigin();
    location.reload();
  }
  function submit(event: SubmitEvent): void {
    event.preventDefault();
    if (!windows) void confirmLogin();
  }
  async function confirmLogin(choice?: AccountChoice): Promise<void> {
    if (busy || (typeof choice !== 'object' && (!username.trim() || !password))) return;
    if (windows && (!selected || selected !== windows.selected)) {
      username = '';
      password = '';
      copy = '';
      error = 'The selected Hub changed. Choose it again.';
      return;
    }
    busy = true;
    error = null;
    const secret = password;
    if (windows) {
      password = '';
      passwordField++;
    }
    try {
      if (choice === undefined) await signIn(username.trim(), secret);
      else if (typeof choice === 'object') await signIn('', '', choice);
      else await signIn(username.trim(), secret, choice);
      password = '';
      if (windows) username = '';
    } catch (failure) {
      error = messageFor(failure);
    } finally {
      busy = false;
    }
  }
</script>

<section class="card" aria-labelledby="sign-in-title">
  <h1 id="sign-in-title" class="title" tabindex="-1">{t('auth.title')}</h1>
  {#if selected}
    <p class="body">{selected.name} · {selected.origin}</p>
    <p class="body">{selected.warning}</p>
    {#if notice}<p role="status">{notice}</p>{/if}
    {#each selected.saved as profile (profile.id)}
      <Button disabled={busy} variant="tonal" onclick={() => void confirmLogin(profile)}>
        Continue as {profile.username} · {profile.role}
      </Button>
    {/each}
  {:else}
    <p class="body">{hubName ? `${hubName} · ${t('auth.body')}` : t('auth.body')}</p>
  {/if}

  <form class="form" onsubmit={submit} autocomplete="on" novalidate>
    <TextField
      label={t('auth.username')}
      bind:value={username}
      name="username"
      disabled={Boolean(windows && busy)}
      autocomplete="username"
      autocorrect="off"
      enterkeyhint="next"
      autocapitalize="none"
      spellcheck={false}
      required
    />
    {#key passwordField}
      <TextField
        disabled={Boolean(windows && busy)}
        label={t('auth.password')}
        type="password"
        bind:value={password}
        name="password"
        autocomplete="current-password"
        autocapitalize="none"
        autocorrect="off"
        spellcheck={false}
        enterkeyhint="go"
        showPasswordLabel={t('actions.show_password')}
        hidePasswordLabel={t('actions.hide_password')}
        error={error ?? undefined}
        required
      />
    {/key}
    {#if windows && selected}
      <Button
        type="button"
        variant="text"
        aria-expanded={help}
        onclick={() => {
          help = !help;
          copy = '';
        }}
      >
        Password manager help
      </Button>
      {#if help}
        <p class="body">
          Choose the matching Hub entry. Paste with Ctrl+V and confirm sign-in.
          {#if selected.hubUri}
            Save both URLs in one Bitwarden entry with Host matching. The local URL includes this
            Hub’s ID.
          {:else}
            Use a separate named entry per Hub. No verified local hostname is available.
          {/if}
        </p>
        <p class="body">{selected.autoFill}</p>
        <Button type="button" variant="outlined" onclick={() => void copyUrl()}>
          Copy AutoFill URL
        </Button>
        {#if selected.hubUri}
          <Button type="button" variant="outlined" onclick={() => void copyUrl(true)}>
            Copy Hub URL
          </Button>
        {/if}
        {#if copy}<p role="status">{copy}</p>{/if}
        <p class="body">
          The shared URL only identifies Harmony-NG. Your credentials go directly to your Hub.
        </p>
      {/if}
      {#if selected.canRemember}
        <p class="body">On a trusted PC, Windows can store a revocable token for this account.</p>
        <Button
          type="button"
          disabled={busy || !username.trim() || !password}
          onclick={() => void confirmLogin('remember')}
        >
          Sign in and remember
        </Button>
      {/if}
      <Button
        type="button"
        variant="tonal"
        disabled={busy || !username.trim() || !password}
        onclick={() => void confirmLogin('once')}
      >
        Sign in once
      </Button>
      <Button type="button" variant="text" onclick={() => void chooseHub()}>
        Choose another Hub
      </Button>
    {:else}
      {#if pickPassword}
        <Button type="button" variant="tonal" onclick={autofill} disabled={busy}>
          {t('auth.autofill')}
        </Button>
      {/if}
      <Button type="submit" size="large" loading={busy} disabled={!username.trim() || !password}>
        {t('auth.submit')}
      </Button>
    {/if}
  </form>
</section>

<style>
  .card {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    max-width: 420px;
    margin: var(--space-6) auto 0;
    padding: var(--space-6) var(--space-5);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .title {
    margin: 0;
    color: var(--text);
    font-size: var(--size-screen-title);
    font-weight: 500;
    outline: none;
  }

  .body {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }

  .form {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    margin-top: var(--space-2);
  }
</style>
