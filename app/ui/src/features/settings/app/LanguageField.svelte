<script lang="ts">
  import SelectField from '../../../lib/components/SelectField.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../../lib/components/snackbar.svelte.js';
  import {
    detectBrowserLocale,
    followBrowserLocale,
    getLocale,
    isFollowingBrowser,
    isLocale,
    LOCALES,
    setLocale,
    t,
  } from '../../../lib/i18n/index.svelte';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * The app's language (docs/UI_INVENTORY.md 2.1.04, UI_DESIGN.md 7.6 App), kept on this device.
   * Each language by its own name, after "System", which forgets the choice and follows the
   * browser language. A language whose texts cannot be loaded leaves the one shown.
   */
  interface Props {
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let { snackbar = appSnackbar() }: Props = $props();

  const SYSTEM = 'system';

  // While the browser language could not be loaded, the field shows the language in use, so
  // picking "System" tries again.
  function current(): string {
    return isFollowingBrowser() && getLocale() === detectBrowserLocale() ? SYSTEM : getLocale();
  }

  // Follows the language the app shows, also when two picks overlap and the earlier one fails;
  // a pick sets it until then.
  let value = $derived<string>(current());
  const languages = LOCALES.map((locale) => ({ value: locale.code, label: locale.name }));
  const options = $derived([
    {
      value: SYSTEM,
      label: t('app_settings.language_system', {
        language: LOCALES.find((locale) => locale.code === detectBrowserLocale())?.name ?? '',
      }),
    },
    ...languages,
  ]);

  async function choose(code: string): Promise<void> {
    try {
      if (code === SYSTEM) await followBrowserLocale();
      else if (isLocale(code)) await setLocale(code);
    } catch (error) {
      // Back to the choice still in use, on the same select, so the focus stays on it.
      value = current();
      showFailure(snackbar, t('app_settings.language_failed', { error: errorMessage(error) }));
    }
  }
</script>

<SelectField
  label={t('app_settings.language')}
  hint={t('app_settings.language_hint')}
  bind:value
  {options}
  onchange={choose}
/>
