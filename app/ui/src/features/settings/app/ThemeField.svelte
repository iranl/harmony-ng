<script lang="ts">
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { initTheme, isThemePreference, type ThemeStore } from '../../../lib/design/theme.svelte';
  import { t } from '../../../lib/i18n/index.svelte';

  /** The app's theme (UI_DESIGN.md 7.6 App), applied at once and kept on this device. */
  interface Props {
    theme?: Pick<ThemeStore, 'preference' | 'setPreference'>;
  }

  let { theme = initTheme() }: Props = $props();

  const options = $derived([
    {
      value: 'system',
      label: t('app_settings.theme_system'),
      description: t('app_settings.theme_system_hint'),
    },
    { value: 'dark', label: t('status.theme_dark') },
    { value: 'light', label: t('status.theme_light') },
    { value: 'signature', label: t('status.theme_signature') },
    { value: 'signature-glass', label: t('status.theme_signature_glass') },
  ]);

  function choose(value: string | number): void {
    if (isThemePreference(value)) theme.setPreference(value);
  }
</script>

<SectionLabel label={t('app_settings.theme')} />
<RadioGroup label={t('app_settings.theme')} {options} value={theme.preference} onchange={choose} />
