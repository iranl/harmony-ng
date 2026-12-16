<script lang="ts">
  import SelectField from '../../../lib/components/SelectField.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../../lib/components/snackbar.svelte.js';
  import { getLocale, isLocale, LOCALES, setLocale, t } from '../../../lib/i18n/index.svelte';
  import { errorMessage } from '../../../lib/util/errors';

  /**
   * The app's language (docs/UI_INVENTORY.md 2.1.04, UI_DESIGN.md 7.6 App), kept on this device.
   * Each language by its own name. A language whose texts cannot be loaded leaves the one shown.
   */
  interface Props {
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let { snackbar = appSnackbar() }: Props = $props();

  // Follows the language the app shows, also when two picks overlap and the earlier one fails;
  // a pick sets it until then.
  let value = $derived<string>(getLocale());
  const options = LOCALES.map((locale) => ({ value: locale.code, label: locale.name }));

  async function choose(code: string): Promise<void> {
    if (!isLocale(code)) return;
    try {
      await setLocale(code);
    } catch (error) {
      // Back to the language still in use, on the same select, so the focus stays on it.
      value = getLocale();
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
