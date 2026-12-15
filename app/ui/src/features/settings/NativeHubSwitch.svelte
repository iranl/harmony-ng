<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { forgetHubOrigin, savedHubOrigin } from '../../lib/platform/shell-hub';
  import type { AuthSession } from '../../lib/services/auth.svelte';

  let { windows }: { windows?: AuthSession['windows'] } = $props();
  const origin = savedHubOrigin();

  async function switchHub() {
    await windows?.cancel();
    forgetHubOrigin();
    location.reload();
  }
</script>

<Button variant="text" size="small" onclick={switchHub}>
  {t('auth.switch_hub')}{#if origin}
    · {origin}{/if}
</Button>
