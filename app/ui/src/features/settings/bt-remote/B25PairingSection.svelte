<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import Progress from '../../../lib/components/Progress.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import StatusDot from '../../../lib/components/StatusDot.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { BtRemoteStatus } from '../../../lib/services/types';
  import { foundRemotes, remoteLink, stateKey } from './b25-status';

  /**
   * The remote's status and pairing (docs/UI_INVENTORY.md 10.01 and 10.02): scan for the remotes
   * in range, stop the scan, pick one and pair it, unpair the paired one. The line under the
   * buttons says where it stands. Scan and Unpair need the Bluetooth service: without it the Hub
   * would forget the remote only until the service starts again.
   */
  interface Props {
    status: BtRemoteStatus | null;
    name: string;
    /** The pinned remote's address, '' when none is. */
    pinned: string;
    /** What the last pairing or unpairing request did, until the next scan. */
    note: string | null;
    onscan: () => void;
    onstop: () => void;
    onpair: (addr: string) => void;
    onunpair: () => void;
  }

  let { status, name, pinned, note, onscan, onstop, onpair, onunpair }: Props = $props();

  let chosen = $state('');

  const link = $derived(remoteLink(status, pinned));
  const scanning = $derived(status?.scanning === true);
  const found = $derived(foundRemotes(status));
  const stateText = $derived.by(() => {
    const key = stateKey(status?.state);
    return key ? t(key) : status?.state;
  });
  const running = $derived(status?.running !== false);

  const linkText = $derived(t(`b25.link_${link}`));

  const options = $derived(
    found.map((remote) => ({
      value: remote.addr,
      label: t(remote.rssi === undefined ? 'b25.found_entry' : 'b25.found_entry_rssi', {
        name: remote.name || t('b25.unnamed'),
        addr: remote.addr,
        rssi: remote.rssi ?? '',
      }),
    })),
  );

  const line = $derived.by(() => {
    if (scanning) return t('b25.scanning');
    if (note) return note;
    if (!status?.devices) return t('b25.scan_hint');
    return found.length ? t('b25.found', { count: found.length }) : t('b25.none_found');
  });
</script>

<SectionLabel label={t('b25.status')} id="b25-status" />
<ListGroup labelledby="b25-status">
  <ListRow title={name} subtitle={pinned || t('b25.not_paired')}>
    {#snippet trailing()}
      <StatusDot
        label={linkText}
        tone={link === 'connected' ? 'live' : link === 'paired' ? 'attention' : 'inactive'}
      />
    {/snippet}
  </ListRow>
  {#if stateText}
    <ListRow title={t('b25.state')} value={stateText} />
  {/if}
</ListGroup>

<SectionLabel label={t('b25.pairing')} />
<div class="pairing">
  <div class="buttons">
    {#if scanning}
      <Button variant="outlined" onclick={onstop}>{t('b25.stop_scan')}</Button>
    {:else}
      <Button variant="tonal" disabled={!running} onclick={onscan}>{t('b25.scan')}</Button>
    {/if}
    {#if pinned}
      <Button variant="outlined" disabled={!running} onclick={onunpair}>{t('b25.unpair')}</Button>
    {/if}
  </div>
  {#if scanning}
    <Progress label={t('b25.scanning')} />
  {/if}
  <p class="line" role="status">{line}</p>
  {#if options.length}
    <RadioGroup
      label={t('b25.found_label')}
      {options}
      value={chosen}
      onchange={(value) => (chosen = String(value))}
    />
    <div>
      <Button
        disabled={!chosen || !found.some((remote) => remote.addr === chosen)}
        onclick={() => onpair(chosen)}
      >
        {t('b25.pair')}
      </Button>
    </div>
  {/if}
</div>

<style>
  .pairing {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .buttons {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .line {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    line-height: 1.4;
  }
</style>
