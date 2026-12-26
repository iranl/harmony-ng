<script lang="ts">
  import type { Snippet } from 'svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { KeySnippet } from './Dpad.svelte';
  import type { RemoteKey } from './keys';
  import KeySlots from './KeySlots.svelte';
  import { BELOW, type Slot } from './web-edit';

  /** The three places below the arrows (docs/UI_DESIGN.md 7.3), in one row without a title. */
  interface Props {
    keys: readonly (RemoteKey | null)[];
    key: KeySnippet;
    /** An empty place; nothing when left out. */
    empty?: Snippet<[place: Slot]>;
  }

  let { keys, key, empty }: Props = $props();
</script>

<div role="group" aria-label={t('remote.below_arrows')}>
  <KeySlots section={BELOW} {keys} columns={keys.length} {key} {empty} />
</div>
