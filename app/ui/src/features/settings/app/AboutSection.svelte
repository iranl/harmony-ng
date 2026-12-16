<script lang="ts">
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t } from '../../../lib/i18n/index.svelte';

  /**
   * About the app (UI_DESIGN.md 7.6 App): its release, the licences of the packages it bundles
   * (`licenses.txt`, written next to the app by the build) and where to ask for help.
   */
  const REPOSITORY = 'https://github.com/iranl/harmony-ng';
</script>

<SectionLabel label={t('app_settings.about')} id="about-label" />
<ListGroup labelledby="about-label">
  <ListRow title={t('app_settings.version')} value={__APP_VERSION__} />
  <ListRow
    title={t('app_settings.licences')}
    subtitle={t('app_settings.licences_hint')}
    href="licenses.txt"
    external
  />
  <ListRow
    title={t('app_settings.support')}
    subtitle={t('app_settings.support_hint')}
    href={REPOSITORY}
    external
  />
</ListGroup>
