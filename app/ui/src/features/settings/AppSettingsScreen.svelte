<script lang="ts">
  import LanguageField from './app/LanguageField.svelte';

  /** The app's own preferences, kept on this device (docs/UI_DESIGN.md 7.6 App). */
</script>

<div class="app-settings">
  <LanguageField />
</div>

<style>
  .app-settings {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
</style>
