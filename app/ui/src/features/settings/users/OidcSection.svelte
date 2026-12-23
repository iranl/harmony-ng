<script lang="ts">
  import { onMount } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { getOidcConfig, saveOidcConfig, type AccessHttp } from '../../../lib/services/access';
  import { HubError } from '../../../lib/services/http';
  import type { OidcConfig, OidcConfigChange } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * Single sign-on with OpenID Connect (docs/UI_INVENTORY.md 16.27, docs/API.md 11.7, setup in
   * docs/OIDC.md). Offered only while sign-in is on; the password login stays.
   */
  interface Props {
    http: AccessHttp;
    authEnabled: boolean;
  }

  let { http, authEnabled }: Props = $props();

  let config = $state.raw<OidcConfig | null>(null);
  let loadFailed = $state(false);
  // A Hub without single sign-on (older firmware) answers 404: no section then
  let unsupported = $state(false);
  let open = $state(false);
  let busy = $state(false);
  let failure = $state<string | null>(null);

  // The form, filled from the Hub's settings when it opens
  let enabled = $state(false);
  let issuer = $state('');
  let clientId = $state('');
  let clientSecret = $state('');
  let redirectUri = $state('');
  let scopes = $state('');
  let usernameClaim = $state('');
  let roleClaim = $state('');
  let adminValues = $state('');
  let userValues = $state('');
  let label = $state('');

  async function load(): Promise<void> {
    try {
      config = await getOidcConfig(http);
      loadFailed = false;
    } catch (error) {
      if (error instanceof HubError && error.status === 404) unsupported = true;
      else loadFailed = true;
    }
  }

  onMount(() => void load());

  const list = (values: string[]) => values.join(', ');
  const split = (text: string) =>
    text
      .split(',')
      .map((value) => value.trim())
      .filter((value) => value !== '');

  function openSheet(): void {
    if (!config) return;
    enabled = config.enabled;
    issuer = config.issuer;
    clientId = config.client_id;
    clientSecret = '';
    redirectUri = config.redirect_uri || config.redirect_uri_hint || '';
    scopes = config.scopes;
    usernameClaim = config.username_claim;
    roleClaim = config.role_claim;
    adminValues = list(config.admin_values);
    userValues = list(config.user_values);
    label = config.label;
    failure = null;
    open = true;
  }

  async function save(): Promise<void> {
    const change: OidcConfigChange = {
      enabled,
      issuer: issuer.trim(),
      client_id: clientId.trim(),
      redirect_uri: redirectUri.trim(),
      scopes: scopes.trim(),
      username_claim: usernameClaim.trim(),
      role_claim: roleClaim.trim(),
      admin_values: split(adminValues),
      user_values: split(userValues),
      label: label.trim(),
    };
    // Left out, the stored secret stays
    if (clientSecret !== '') change.client_secret = clientSecret;
    busy = true;
    failure = null;
    try {
      await saveOidcConfig(http, change);
      open = false;
      clientSecret = '';
      appSnackbar().show(t('users.sso_saved'));
      await load();
    } catch (error) {
      failure = errorMessage(error);
    } finally {
      busy = false;
    }
  }

  const subtitle = $derived(
    !config
      ? ''
      : !authEnabled
        ? t('users.sso_needs_sign_in')
        : config.enabled && config.usable
          ? t('users.sso_offered', { label: config.label })
          : t('users.sso_not_offered'),
  );
</script>

{#if !unsupported}
  <SectionLabel label={t('users.sso')} id="sso-label" />
  {#if loadFailed}
    <Banner
      tone="error"
      message={t('users.sso_load_failed')}
      action={{ label: t('actions.retry'), onclick: () => void load() }}
    />
  {:else}
    <ListGroup labelledby="sso-label">
      <ListRow title={t('users.sso_provider')} {subtitle}>
        {#snippet trailing(titleId)}
          <Button
            context={titleId}
            size="small"
            variant="tonal"
            disabled={!config}
            onclick={openSheet}
          >
            {t(config?.issuer ? 'users.change' : 'users.set_up')}
          </Button>
        {/snippet}
      </ListRow>
    </ListGroup>
  {/if}
{/if}

<FormSheet
  {open}
  title={t('users.sso')}
  closeLabel={t('actions.close')}
  submitLabel={t('actions.save')}
  message={t('users.sso_help')}
  {busy}
  error={failure}
  onsubmit={() => void save()}
  onclose={() => {
    open = false;
    clientSecret = '';
  }}
>
  <SwitchRow
    label={t('users.sso_enabled')}
    description={authEnabled ? undefined : t('users.sso_needs_sign_in')}
    bind:checked={enabled}
  />
  <TextField
    label={t('users.sso_issuer')}
    type="url"
    autocapitalize="none"
    spellcheck="false"
    bind:value={issuer}
  />
  <TextField
    label={t('users.sso_client_id')}
    autocapitalize="none"
    spellcheck="false"
    bind:value={clientId}
  />
  <TextField
    label={t('users.sso_client_secret')}
    type="password"
    autocomplete="off"
    showPasswordLabel={t('actions.show_password')}
    hidePasswordLabel={t('actions.hide_password')}
    hint={config?.has_client_secret ? t('users.sso_secret_kept') : undefined}
    bind:value={clientSecret}
  />
  <TextField
    label={t('users.sso_redirect_uri')}
    type="url"
    autocapitalize="none"
    spellcheck="false"
    hint={config?.redirect_uri_hint && redirectUri !== config.redirect_uri_hint
      ? t('users.sso_redirect_hint', { uri: config.redirect_uri_hint })
      : undefined}
    bind:value={redirectUri}
  />
  <TextField label={t('users.sso_label')} bind:value={label} />
  <TextField
    label={t('users.sso_role_claim')}
    autocapitalize="none"
    spellcheck="false"
    bind:value={roleClaim}
  />
  <TextField
    label={t('users.sso_admin_values')}
    autocapitalize="none"
    spellcheck="false"
    bind:value={adminValues}
  />
  <TextField
    label={t('users.sso_user_values')}
    autocapitalize="none"
    spellcheck="false"
    bind:value={userValues}
  />
  <TextField
    label={t('users.sso_username_claim')}
    autocapitalize="none"
    spellcheck="false"
    bind:value={usernameClaim}
  />
  <TextField
    label={t('users.sso_scopes')}
    autocapitalize="none"
    spellcheck="false"
    bind:value={scopes}
  />
</FormSheet>
