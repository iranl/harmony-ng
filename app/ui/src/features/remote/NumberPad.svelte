<script lang="ts">
  import Chip from '../../lib/components/Chip.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { Device } from '../../lib/services/types';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import { digitCommand, numberDevices, type RemoteKey } from './keys';
  import RemoteKeyButton from './RemoteKey.svelte';

  /**
   * 0 to 9 (UI_INVENTORY 3.16), sent to the device picked above the keys when several devices of
   * the remote have digits: each digit as that device names it (`1`, `Number1`, `Num1`, `Digit1`).
   */
  interface Props {
    devices: readonly Device[];
    /** The device picked until the user picks another: the one the Buttons step chose, by id. */
    preferred?: string | null;
    sender: Pick<CommandSender, 'send'>;
    onpreview?: (text: string | null) => void;
  }

  let { devices, preferred = null, sender, onpreview }: Props = $props();

  const labelId = $props.id();
  const DIGITS = [1, 2, 3, 4, 5, 6, 7, 8, 9, 0];
  const candidates = $derived(numberDevices(devices));
  let picked = $state<string | null>(null);
  // The preferred device, else the first with digits, until another is picked, and again if the
  // picked one goes.
  const target = $derived(
    candidates.find(({ id }) => id === picked) ??
      candidates.find(({ id }) => id === preferred) ??
      candidates[0],
  );

  function digitKey(device: Device, digit: number): RemoteKey {
    const command = digitCommand(device, digit);
    return { label: String(digit), binding: command ? { device, command } : null, repeats: false };
  }
</script>

{#if target}
  <div class="number-pad">
    {#if candidates.length > 1}
      <div class="devices" role="group" aria-labelledby={labelId}>
        <span id={labelId} class="label">{t('remote.number_device')}</span>
        {#each candidates as device (device.id)}
          <!-- One device at a time: a press on the picked one keeps it. -->
          <Chip
            variant="filter"
            label={device.name}
            bind:selected={
              () => device.id === target.id,
              (on) => {
                if (on) picked = device.id;
              }
            }
          />
        {/each}
      </div>
    {/if}
    <div class="digits" dir="ltr">
      {#each DIGITS as digit (digit)}
        <RemoteKeyButton key={digitKey(target, digit)} {sender} {onpreview} />
      {/each}
    </div>
  </div>
{:else}
  <p class="none">{t('remote.no_numbers')}</p>
{/if}

<style>
  .number-pad {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .devices {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }

  .label,
  .none {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .digits {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: var(--space-2);
  }

  /* 0 under 8, as on a phone. */
  .digits > :global(:last-child) {
    grid-column: 2;
  }

  .digits > :global(.remote-key) {
    font-size: var(--size-row);
  }
</style>
