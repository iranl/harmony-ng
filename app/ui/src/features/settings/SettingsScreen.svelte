<script lang="ts">
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import { t } from '../../lib/i18n/index.svelte';
</script>

<ScreenTitle title={t('nav.settings')} />

<ListGroup label={t('nav.settings')}>
  <ListRow
    title={t('screen.add_remote')}
    subtitle={t('add_remote.intro')}
    href="#/settings/remotes/add"
    chevron
  />
</ListGroup>
