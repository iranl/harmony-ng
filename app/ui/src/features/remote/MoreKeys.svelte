<script lang="ts">
  import backIcon from '@phosphor-icons/core/assets/regular/arrow-left.svg?raw';
  import { tick } from 'svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { Device } from '../../lib/services/types';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import AllCommands from './AllCommands.svelte';
  import NumberPad from './NumberPad.svelte';
  import SendLog from './SendLog.svelte';

  /**
   * More keys (docs/UI_DESIGN.md 7.3), what is not in the remote's grid: the number pad, then every
   * command of the devices and the log of what was sent, each on a page of its own.
   */
  interface Props {
    devices: readonly Device[];
    /** The number pad's device until another is picked, by id (NumberPad). */
    numberDevice?: string | null;
    sender: Pick<CommandSender, 'send' | 'log'>;
    onpreview?: (text: string | null) => void;
  }

  let { devices, numberDevice, sender, onpreview }: Props = $props();

  const uid = $props.id();
  const backPaths = phosphorPaths(backIcon);

  type View = 'keys' | 'commands' | 'log';
  let view = $state<View>('keys');
  let backButton = $state<HTMLButtonElement>();
  /** The row that opened the page, which has the focus again on Back. */
  let opener: HTMLElement | undefined;

  // The keys stay rendered under a page, hidden, so Back finds its row (and the number pad its
  // device) as they were.
  async function open(next: View, event: MouseEvent): Promise<void> {
    opener = event.currentTarget as HTMLElement;
    view = next;
    await tick();
    backButton?.focus();
  }

  async function back(): Promise<void> {
    view = 'keys';
    await tick();
    opener?.focus();
  }
</script>

<div class="keys" hidden={view !== 'keys'}>
  <section aria-labelledby={`${uid}-numbers`}>
    <SectionLabel id={`${uid}-numbers`} label={t('remote.number_pad')} level={3} />
    <NumberPad {devices} preferred={numberDevice} {sender} {onpreview} />
  </section>
  <ListGroup label={t('remote.more_pages')}>
    <ListRow
      title={t('remote.all_commands')}
      chevron
      onclick={(event) => void open('commands', event)}
    />
    <ListRow title={t('remote.send_log')} chevron onclick={(event) => void open('log', event)} />
  </ListGroup>
</div>
{#if view !== 'keys'}
  <div class="page">
    <div class="page-head">
      <IconButton
        bind:element={backButton}
        variant="ghost"
        aria-label={t('actions.back')}
        icon={backGlyph}
        onclick={() => void back()}
      />
      <h3>{t(view === 'commands' ? 'remote.all_commands' : 'remote.send_log')}</h3>
    </div>
    {#if view === 'commands'}
      <AllCommands {devices} {sender} />
    {:else}
      <SendLog {sender} />
    {/if}
  </div>
{/if}

{#snippet backGlyph()}<Icon paths={backPaths} />{/snippet}

<style>
  .keys:not([hidden]),
  .page {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
  }

  section {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .page-head {
    display: flex;
    align-items: center;
    gap: var(--space-2);
  }

  h3 {
    margin: 0;
    font-size: var(--size-row);
    font-weight: 500;
  }
</style>
