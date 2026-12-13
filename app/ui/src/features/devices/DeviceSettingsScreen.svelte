<script lang="ts">
  import { t } from '../../lib/i18n/index.svelte';
  import type { ScreenProps } from '../../lib/router/routes';
  import PlaceholderNote from '../shell/PlaceholderNote.svelte';

  // Device settings (docs/UI_DESIGN.md 7.5) come with the device editor; the device page links
  // here already. The route has `:id`, declared for the typed screen pattern (router/README.md).
  let { params }: ScreenProps = $props();
</script>

<div data-device-id={params['id']}>
  <PlaceholderNote text={t('screen.placeholder')} />
</div>
