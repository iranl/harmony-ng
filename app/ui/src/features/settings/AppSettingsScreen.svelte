<script lang="ts">
  import SelectField from '../../lib/components/SelectField.svelte';
  import { homeLayout } from '../../lib/design/home-layout.svelte';
  import { initRemoteLayout, isRemoteLayout } from '../../lib/design/remote-layout.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import AboutSection from './app/AboutSection.svelte';
  import LanguageField from './app/LanguageField.svelte';
  import ThemeField from './app/ThemeField.svelte';

  /** The app's own preferences, kept on this device (docs/UI_DESIGN.md 7.6 App). */
  const layout = initRemoteLayout();
</script>

<div class="app-settings">
  <ThemeField />
  <LanguageField />
  <SelectField
    label={t('nav.phone_home')}
    value={homeLayout.classic ? 'classic' : 'standard'}
    options={[
      { value: 'standard', label: t('remote.layout_standard') },
      { value: 'classic', label: t('nav.classic') },
    ]}
    onchange={homeLayout.select}
  />
  <SelectField
    label={t('remote.control_layout')}
    value={layout.preference}
    options={[
      { value: 'standard', label: t('remote.layout_standard') },
      { value: 'split', label: t('remote.layout_split') },
    ]}
    onchange={(value) => {
      if (isRemoteLayout(value)) layout.setPreference(value);
    }}
  />
  <AboutSection />
</div>

<style>
  .app-settings {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
</style>
