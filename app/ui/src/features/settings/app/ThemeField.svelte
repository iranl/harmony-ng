<script lang="ts">
  import { onMount } from 'svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { PLUGIN_THEME_PREFIX } from '../../../lib/design/app-theme';
  import { initTheme, isThemePreference, type ThemeStore } from '../../../lib/design/theme.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { refreshAppThemes } from '../../../lib/services/app-themes';

  /**
   * The app's theme (UI_DESIGN.md 7.6 App), applied at once and kept on this device: the built-in
   * themes, then the Hub's app theme plugins (docs/PLUGINS.md, App themes).
   */
  interface Props {
    theme?: Pick<
      ThemeStore,
      'preference' | 'setPreference' | 'missing' | 'appThemes' | 'setAppThemes'
    >;
    /** Reads the Hub's app themes into the store: a theme installed since start-up shows. */
    load?: () => Promise<void>;
  }

  let { theme = initTheme(), load }: Props = $props();

  onMount(() => {
    void (load ? load() : refreshAppThemes(appHubHttp, theme));
  });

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
    ...theme.appThemes.map((plugin) => ({
      value: `${PLUGIN_THEME_PREFIX}${plugin.id}`,
      label: plugin.name,
      description: t('app_settings.theme_plugin_hint'),
    })),
    // The chosen theme while the Hub does not list it: System can then be picked instead
    ...(theme.missing
      ? [
          {
            value: theme.missing,
            label: theme.missing.slice(PLUGIN_THEME_PREFIX.length),
            description: t('app_settings.theme_plugin_missing'),
            disabled: true,
          },
        ]
      : []),
  ]);

  function choose(value: string | number): void {
    if (isThemePreference(value)) theme.setPreference(value);
  }
</script>

<SectionLabel label={t('app_settings.theme')} />
<RadioGroup
  label={t('app_settings.theme')}
  {options}
  value={theme.missing ?? theme.preference}
  onchange={choose}
/>
