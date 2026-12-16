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

  let failures = $state(0);
  const options = LOCALES.map((locale) => ({ value: locale.code, label: locale.name }));

  async function choose(code: string): Promise<void> {
    if (!isLocale(code)) return;
    try {
      await setLocale(code);
    } catch (error) {
      failures += 1;
      showFailure(snackbar, t('app_settings.language_failed', { error: errorMessage(error) }));
    }
  }
</script>

<!-- Drawn again after a failure, so the field shows the language still in use. -->
{#key failures}
  <SelectField
    label={t('app_settings.language')}
    hint={t('app_settings.language_hint')}
    value={getLocale()}
    {options}
    onchange={choose}
  />
{/key}
