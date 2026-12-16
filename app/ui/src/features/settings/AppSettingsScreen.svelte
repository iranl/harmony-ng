<script lang="ts">
  import AboutSection from './app/AboutSection.svelte';
  import LanguageField from './app/LanguageField.svelte';
  import ThemeField from './app/ThemeField.svelte';

  /** The app's own preferences, kept on this device (docs/UI_DESIGN.md 7.6 App). */
</script>

<div class="app-settings">
  <ThemeField />
  <LanguageField />
  <AboutSection />
</div>

<style>
  .app-settings {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
</style>
