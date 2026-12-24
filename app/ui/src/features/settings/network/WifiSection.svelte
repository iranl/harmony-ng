<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import { HubError, hubUnreachable, type HubHttpClient } from '../../../lib/services/http';
  import { forgetWifi, saveWifi, setWifiCountry, testWifi } from '../../../lib/services/network';
  import type { WifiNetwork } from '../../../lib/services/types';
  import ApplyActions from './ApplyActions.svelte';
  import {
    hubAddresses,
    isOpenNetwork,
    wifiCountryField,
    wifiDirty,
    wifiErrors,
    wifiRequest,
    type ApplyMode,
    type MoveNotice,
    type WifiForm,
  } from './network-form';
  import WayBack from './WayBack.svelte';
  import WifiCountryField from './WifiCountryField.svelte';
  import WifiScanSheet from './WifiScanSheet.svelte';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * The Wi-Fi network (docs/UI_INVENTORY.md 13.05 to 13.10). Testing, applying and restarting
   * all make the Hub try the network first and stay on the one it has when that fails; a network
   * it joins keeps the previous one as a fallback. The page renders it again for each read.
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    /** The network the Hub is on. */
    ssid: string;
    /** Left out by an older Hub, whose save replaces the network. */
    fallbacks: string[] | undefined;
    /** The Wi-Fi country, `""` for the world default; left out by a Hub that has none. */
    country: string | undefined;
    hubId: string | undefined;
    mdns: boolean;
    /** Reads the network again; the save counts as running until the forms show what it stored. */
    onsaved: (notice?: MoveNotice) => Promise<void>;
  }

  let { http, ssid, fallbacks, country, hubId, mdns, onsaved }: Props = $props();

  const savedSsid = untrack(() => ssid);
  let form = $state<WifiForm>({ ssid: savedSsid, password: '', hidden: false, open: false });
  // Apply country does not read the Hub again, which would start the forms over: it is kept here.
  let storedCountry = $state(untrack(() => country));
  let selectedCountry = $state(untrack(() => storedCountry ?? ''));
  let running = $state<ApplyMode | 'test' | 'country' | null>(null);
  let confirming = $state<'test' | 'apply' | 'reboot' | null>(null);
  let forgetting = $state<string | null>(null);
  let scanOpen = $state(false);

  const errors = $derived(wifiErrors(form));
  const firstError = $derived(Object.values(errors)[0]);
  const dirty = $derived(wifiDirty(form, savedSsid));
  const countryChanged = $derived(storedCountry !== undefined && selectedCountry !== storedCountry);
  guardUnsavedChanges(() => dirty || countryChanged, { saving: () => running !== null });

  // A new network gives the Hub another address: its mDNS name follows it.
  const addresses = $derived(hubAddresses({ hubId, mdns }));

  const confirmTitle: Record<'test' | 'apply' | 'reboot', MessageKey> = {
    test: 'network.wifi_test_confirm',
    apply: 'network.wifi_apply_confirm',
    reboot: 'network.reboot_confirm',
  };

  function pick(network: WifiNetwork): void {
    scanOpen = false;
    form.ssid = network.ssid;
    form.open = isOpenNetwork(network.security);
    form.password = '';
  }

  function request(mode: ApplyMode | 'test'): void {
    if (mode === 'save') void run('save');
    else confirming = mode;
  }

  /**
   * A switch that worked can take the Hub to a network this page does not reach: then no answer
   * comes back, which is not a failure (android-app saveWifiConfig reads it the same way).
   */
  async function run(mode: ApplyMode | 'test'): Promise<void> {
    confirming = null;
    running = mode;
    try {
      const request = {
        ...wifiRequest(form),
        ...wifiCountryField(mode, selectedCountry, storedCountry),
      };
      if (mode === 'test') await testWifi(http, request);
      else await saveWifi(http, { ...request, apply: mode });
      appSnackbar().show(
        t(
          mode === 'save'
            ? 'network.wifi_saved'
            : mode === 'reboot'
              ? 'network.restarting'
              : 'network.wifi_joined',
          { ssid: form.ssid },
        ),
      );
      await onsaved(
        mode === 'save'
          ? undefined
          : {
              message: t(
                mode === 'reboot' ? 'network.notice_restarting' : 'network.notice_joined',
                {
                  ssid: form.ssid,
                },
              ),
              addresses,
            },
      );
    } catch (error) {
      if (mode !== 'save' && error instanceof HubError && error.status === null) {
        await onsaved({ message: t('network.notice_no_answer', { ssid: form.ssid }), addresses });
      } else {
        // The Hub went back to its network: the form keeps what was typed.
        appSnackbar().show(t('network.wifi_failed', { error: errorMessage(error) }));
      }
    } finally {
      running = null;
    }
  }

  /** The Hub puts its country back when its link does not return with the new one. */
  async function applyCountry(): Promise<void> {
    const next = selectedCountry;
    running = 'country';
    try {
      await setWifiCountry(http, next);
      storedCountry = next;
      appSnackbar().show(t('network.country_applied'));
    } catch (error) {
      appSnackbar().show(
        hubUnreachable(error)
          ? t('network.country_no_answer')
          : t('network.country_failed', { error: errorMessage(error) }),
      );
    } finally {
      running = null;
    }
  }

  async function forget(name: string): Promise<void> {
    forgetting = null;
    try {
      await forgetWifi(http, name);
      appSnackbar().show(t('network.forgotten', { ssid: name }));
      await onsaved();
    } catch (error) {
      appSnackbar().show(t('network.forget_failed', { error: errorMessage(error) }));
    }
  }
</script>

<!-- Its own box, so the sticky Save bar stays with this form and does not cover the next one. -->
<div class="form">
  <SectionLabel label={t('network.wifi_settings')} id="wifi-label" />
  <div class="fields">
    <div>
      <TextField
        label={t('network.ssid')}
        autocomplete="off"
        error={errors.ssid && t(errors.ssid)}
        bind:value={form.ssid}
      />
      <div class="inline-action">
        <Button size="small" variant="text" onclick={() => (scanOpen = true)}>
          {t('network.scan')}
        </Button>
      </div>
    </div>
    {#if !form.open}
      <TextField
        type="password"
        label={t('network.password')}
        hint={t('network.password_hint')}
        error={errors.password && t(errors.password)}
        autocomplete="new-password"
        showPasswordLabel={t('actions.show_password')}
        hidePasswordLabel={t('actions.hide_password')}
        bind:value={form.password}
      />
    {/if}
  </div>
  <div class="switches">
    <SwitchRow
      label={t('network.hidden')}
      description={t('network.hidden_hint')}
      bind:checked={form.hidden}
    />
    <SwitchRow label={t('network.open')} bind:checked={form.open} />
  </div>
  {#if storedCountry !== undefined}
    <WifiCountryField
      stored={storedCountry}
      withNetwork={dirty}
      applying={running === 'country'}
      disabled={running !== null}
      onapply={() => void applyCountry()}
      bind:value={selectedCountry}
    />
  {/if}
  <p class="hint">{t('network.wifi_hint')}</p>
  <div class="test">
    <Button
      variant="text"
      disabled={!form.ssid || Boolean(firstError) || running !== null}
      loading={running === 'test'}
      onclick={() => request('test')}
    >
      {t('network.test')}
    </Button>
  </div>
  <ApplyActions
    context="wifi-label"
    {dirty}
    {running}
    problem={firstError && t(firstError)}
    storeOff={countryChanged}
    onsave={(mode) => request(mode)}
  />
</div>

{#if fallbacks}
  <SectionLabel label={t('network.fallbacks')} id="fallbacks-label" />
  <p class="hint">{t('network.fallbacks_hint')}</p>
  {#if fallbacks.length}
    <ListGroup labelledby="fallbacks-label">
      {#each fallbacks as name (name)}
        <ListRow title={name}>
          {#snippet trailing(titleId)}
            <Button
              context={titleId}
              size="small"
              variant="tonal"
              onclick={() => (forgetting = name)}
            >
              {t('network.forget')}
            </Button>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {:else}
    <p class="hint">{t('network.fallbacks_none')}</p>
  {/if}
{/if}

<WifiScanSheet open={scanOpen} {http} onpick={pick} onclose={() => (scanOpen = false)} />

<Dialog
  open={confirming !== null}
  destructive={confirming === 'reboot'}
  title={t(confirmTitle[confirming ?? 'apply'], { ssid: form.ssid })}
  message={t('network.wifi_moves')}
  confirmLabel={t(
    confirming === 'test'
      ? 'network.test'
      : confirming === 'reboot'
        ? 'network.save_reboot'
        : 'network.save_apply',
  )}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void run(confirming ?? 'apply')}
  oncancel={() => (confirming = null)}
>
  <WayBack {addresses} />
</Dialog>

<Dialog
  open={forgetting !== null}
  destructive
  title={t('network.forget_confirm', { ssid: forgetting ?? '' })}
  message={t('network.forget_message')}
  confirmLabel={t('network.forget')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void forget(forgetting ?? '')}
  oncancel={() => (forgetting = null)}
/>

<style>
  /* The label inside no longer follows the previous section, which spaces section labels. */
  .form {
    margin-top: var(--space-6);
  }

  .fields {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .inline-action,
  .test {
    display: flex;
    justify-content: flex-end;
    margin-top: var(--space-1);
  }

  .switches {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    margin-top: var(--space-4);
  }

  .hint {
    margin: var(--space-2) 0 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.4;
  }
</style>
