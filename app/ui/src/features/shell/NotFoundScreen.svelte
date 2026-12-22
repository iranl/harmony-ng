<script lang="ts">
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { t } from '../../lib/i18n/index.svelte';
</script>

<div class="not-found">
  <ScreenTitle title={t('nav.not_found')} />
  <p class="not-found__body">{t('nav.not_found_body')}</p>
  <a class="not-found__link" href="#/remote">{t('nav.open_remote')}</a>
</div>

<style>
  .not-found {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: var(--space-4);
  }

  .not-found__body {
    margin: 0;
    color: var(--text-variant);
    font-family: var(--font-sans);
    font-size: var(--size-body);
    line-height: 1.5;
  }

  .not-found__link {
    display: inline-flex;
    align-items: center;
    min-height: var(--touch-min);
    padding: 0 var(--space-4);
    border-radius: var(--radius-full);
    background: var(--primary-container);
    color: var(--on-primary-container);
    font-family: var(--font-sans);
    font-size: var(--size-body);
    font-weight: 500;
    text-decoration: none;
  }

  .not-found__link:focus-visible {
    outline: 2px solid var(--primary);
    outline-offset: 2px;
    box-shadow: 0 0 0 2px var(--canvas);
  }
</style>
