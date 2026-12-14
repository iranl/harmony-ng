<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubs } from '../../../lib/services/app-hub';
  import type { SavedHub } from '../../../lib/services/hubs.svelte';
  import { signInFailure } from '../../../lib/services/session.svelte';
  import { failureText } from '../../session/sign-in-failure';
  import {
    addressProblem,
    saveHubForm,
    testHub,
    type HubFormDeps,
    type HubTestResult,
    type SavedHubResult,
  } from './saved-hub-form';

  /**
   * Add or edit a Hub (docs/UI_INVENTORY.md 17.03): name, address, an optional user and password,
   * and Test. The password only makes this app's access token on the Hub (17.04): it is cleared
   * once the form is saved or closed, and never stored.
   */
  interface Props {
    open: boolean;
    /** The Hub edited; null to add one. */
    editing?: SavedHub | null;
    /** Values to start from, such as a Hub the scan found. */
    initial?: { name: string; address: string };
    deps?: HubFormDeps;
    onsaved: (result: SavedHubResult) => void;
    onclose: () => void;
  }

  let {
    open,
    editing = null,
    initial,
    deps = { hubs: appHubs() },
    onsaved,
    onclose,
  }: Props = $props();

  let name = $state('');
  let address = $state('');
  let username = $state('');
  let password = $state('');
  let showErrors = $state(false);
  let busy = $state(false);
  let testing = $state(false);
  let failure = $state<string | null>(null);
  let tested = $state<string | null>(null);
  // Counts the Tests and the openings: an answer for an earlier one is dropped.
  let tests = 0;

  const addressError = $derived(addressProblem(address, deps.hubs.hubs, editing));
  // A password without a name, or the other way round, would be dropped without a word.
  const loginError = $derived(
    Boolean(username.trim()) !== Boolean(password) ? t('hubs.login_incomplete') : null,
  );

  // Each opening starts from the Hub edited, the one found, or nothing.
  $effect.pre(() => {
    if (!open) return;
    name = editing?.name ?? initial?.name ?? '';
    address = editing?.url ?? initial?.address ?? '';
    username = '';
    password = '';
    showErrors = false;
    failure = null;
    tested = null;
    testing = false;
    tests += 1;
  });

  const values = () => ({ name, address, username, password });

  function testText(result: HubTestResult): string {
    switch (result.kind) {
      case 'no-hub':
        return t('hubs.test_no_hub');
      case 'refused':
        return failureText(signInFailure(result.error));
      case 'found':
        return t(result.login === 'accepted' ? 'hubs.test_signed_in' : 'hubs.test_found', {
          version: result.version ?? '?',
        });
    }
  }

  async function test(): Promise<void> {
    if (addressError || loginError) {
      showErrors = true;
      return;
    }
    const run = ++tests;
    testing = true;
    tested = null;
    const result = await testHub(values(), deps.clientFor);
    if (run !== tests) return;
    tested = testText(result);
    testing = false;
  }

  async function save(): Promise<void> {
    showErrors = true;
    if (addressError || loginError) return;
    busy = true;
    failure = null;
    try {
      const result = await saveHubForm(values(), editing, deps);
      password = '';
      onsaved(result);
    } catch (error) {
      failure = failureText(signInFailure(error));
    } finally {
      busy = false;
    }
  }

  function close(): void {
    password = '';
    onclose();
  }
</script>

<FormSheet
  {open}
  title={t(editing ? 'hubs.edit' : 'hubs.add')}
  closeLabel={t('actions.close')}
  message={t('hubs.form_message')}
  submitLabel={t(editing ? 'actions.save' : 'hubs.add_submit')}
  {busy}
  error={failure}
  onsubmit={() => void save()}
  onclose={close}
>
  <TextField label={t('hubs.name')} placeholder={t('hubs.name_placeholder')} bind:value={name} />
  <TextField
    label={t('hubs.address')}
    hint={t('hubs.address_hint')}
    inputmode="url"
    autocapitalize="none"
    spellcheck="false"
    error={showErrors && addressError ? t(addressError) : undefined}
    bind:value={address}
  />
  <TextField
    label={t('session.username')}
    hint={t(editing && deps.hubs.login(editing.id) ? 'hubs.login_kept' : 'hubs.login_hint')}
    autocomplete="off"
    autocapitalize="none"
    spellcheck="false"
    bind:value={username}
  />
  <TextField
    label={t('session.password')}
    type="password"
    autocomplete="off"
    showPasswordLabel={t('actions.show_password')}
    hidePasswordLabel={t('actions.hide_password')}
    error={showErrors && loginError ? loginError : undefined}
    bind:value={password}
  />
  {#if tested}
    <p class="tested" role="status">{tested}</p>
  {/if}
  {#snippet actions()}
    <Button variant="outlined" loading={testing} onclick={() => void test()}>
      {t('hubs.test')}
    </Button>
  {/snippet}
</FormSheet>

<style>
  .tested {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }
</style>
