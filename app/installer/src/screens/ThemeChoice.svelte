<script lang="ts">
  import SelectField from '@ui/lib/components/SelectField.svelte';
  import { isThemePreference, type ThemeStore } from '@ui/lib/design/theme.svelte';
  import { t } from '@ui/lib/i18n/index.svelte';

  /** Light, dark or the system's: the web app's theme preference, kept on this computer. */
  interface Props {
    theme: Pick<ThemeStore, 'preference' | 'setPreference'>;
  }

  let { theme }: Props = $props();

  // The web app's words, already in every language; Signature is the web app's own.
  const options = $derived([
    { value: 'system', label: t('app_settings.theme_system') },
    { value: 'light', label: t('status.theme_light') },
    { value: 'dark', label: t('status.theme_dark') },
  ]);

  function choose(value: string): void {
    if (isThemePreference(value)) theme.setPreference(value);
  }
</script>

<div class="theme">
  <SelectField
    label={t('app_settings.theme')}
    {options}
    value={theme.preference}
    onchange={choose}
  />
</div>

<style>
  .theme {
    width: 11rem;
  }
</style>
