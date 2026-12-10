<script lang="ts">
  import { t } from '../../lib/i18n/index.svelte';
  import type { ScreenProps } from '../../lib/router/routes';
  import PlaceholderNote from '../shell/PlaceholderNote.svelte';

  // The route has `:id`: declaring it here keeps the typed screen pattern compiling in the route
  // table (router/README.md). Until the device screen exists, the id is only on the wrapper.
  let { params }: ScreenProps = $props();
</script>

<div data-device-id={params['id']}>
  <PlaceholderNote text={t('screen.placeholder')} />
</div>
