<script lang="ts">
  import { t } from '../../../lib/i18n/index.svelte';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import { servedByHub } from '../../../lib/services/platform';
  import PlaceholderNote from '../../shell/PlaceholderNote.svelte';
  import IconCacheSection from './IconCacheSection.svelte';

  /**
   * Settings, App (docs/UI_DESIGN.md 7.6): the app's own preferences, kept on this device. Theme,
   * language and about come later; the icon pack is for the wrapped apps only, since a page the
   * Hub serves gets the icons from the Hub itself.
   */
  interface Props {
    wrapped?: boolean;
    hub?: Pick<HubStore, 'connection'>;
  }

  let { wrapped = !servedByHub(), hub = getHub() }: Props = $props();
</script>

{#if wrapped}
  <IconCacheSection disabled={hub.connection === 'unreachable'} />
{:else}
  <PlaceholderNote text={t('screen.placeholder')} />
{/if}
