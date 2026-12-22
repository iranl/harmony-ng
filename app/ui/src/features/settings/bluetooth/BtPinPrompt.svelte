<script lang="ts">
  import Banner from '../../../lib/components/Banner.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { BtPin } from '../../../lib/services/types';
  import BtPinSheet from './BtPinSheet.svelte';

  /**
   * What legacy PIN pairing needs from the person (docs/API.md 6.2a): the code a waiting host
   * shows, and why a host that refused a code must start its pairing again.
   */
  interface Props {
    pin: BtPin | undefined;
    onsend: (code: string) => void;
    oncancel: () => void;
  }

  let { pin, onsend, oncancel }: Props = $props();

  /** The request was answered here: the sheet stays closed until the Hub's next request. */
  let answered = $state(false);

  $effect(() => {
    if (pin?.state !== 'waiting') answered = false;
  });

  function answer(reply: () => void): void {
    answered = true;
    reply();
  }
</script>

{#if pin?.state === 'required'}
  <Banner
    tone="warning"
    message={t(pin.reason === 'wrong_pin' ? 'bt.pin_wrong' : 'bt.pin_required', {
      name: pin.name || pin.addr,
    })}
  />
{/if}

<BtPinSheet
  open={pin?.state === 'waiting' && !answered}
  name={pin?.name || pin?.addr || ''}
  onsend={(code) => answer(() => onsend(code))}
  oncancel={() => answer(oncancel)}
/>
