<script lang="ts">
  import playIcon from '@phosphor-icons/core/assets/regular/play.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import type { CommandFields } from '../../../lib/services/commands';
  import type { Device } from '../../../lib/services/types';
  import type { TransportChoice } from '../devices';
  import { hasCommand } from './add-command';
  import { filterBtKeys } from './bt-keys';
  import CreatorStatus from './CreatorStatus.svelte';
  import { CreatorRequest } from './request.svelte';

  /**
   * The standard Bluetooth keys (UI_INVENTORY 7.4.05, legacy `#addModeBtPresets`): filtered by
   * name or code, each tapped on the host to try it, and added; one the device has is marked.
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    /** Taps a code on the device's host; resolves to what the status line says. */
    test: (code: string) => Promise<string>;
    /** Saves the command; resolves to what the status line says. */
    add: (fields: CommandFields) => Promise<string>;
  }

  let { device, choice, test, add }: Props = $props();

  let query = $state('');
  const groups = $derived(filterBtKeys(query));
  const request = new CreatorRequest();
  const playPaths = phosphorPaths(playIcon);
  const plusPaths = phosphorPaths(plusIcon);
</script>

<TextField type="search" label={t('command_add.bt_filter')} bind:value={query} />
<CreatorStatus {request} />

{#each groups as group (group.id)}
  <section>
    <SectionLabel label={t(`command_add.group_${group.id}`)} id={`bt-keys-${group.id}`} />
    {#if group.id === 'ps3'}<p class="note">{t('command_add.ps3_note')}</p>{/if}
    <ListGroup labelledby={`bt-keys-${group.id}`}>
      {#each group.keys as key (key.code)}
        {@const added = hasCommand(device, choice, key)}
        <ListRow
          title={key.name}
          subtitle={key.code}
          badges={added ? [{ label: t('command_add.added') }] : []}
        >
          {#snippet trailing()}
            <span class="actions">
              <IconButton
                variant="ghost"
                aria-label={t('command_add.test_key', { key: key.name })}
                disabled={request.busy}
                icon={playGlyph}
                onclick={() => void request.run(() => test(key.code))}
              />
              {#if !added}
                <IconButton
                  variant="ghost"
                  aria-label={t('command_add.add_key', { key: key.name })}
                  disabled={request.busy}
                  icon={plusGlyph}
                  onclick={() => void request.run(() => add({ name: key.name, raw: key.code }))}
                />
              {/if}
            </span>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  </section>
{:else}
  <EmptyState message={t('command_add.bt_no_match', { query: query.trim() })} />
{/each}

{#snippet playGlyph()}<Icon paths={playPaths} size={20} />{/snippet}
{#snippet plusGlyph()}<Icon paths={plusPaths} size={20} />{/snippet}

<style>
  .actions {
    display: inline-flex;
  }

  .note {
    margin: 0 0 var(--space-2);
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }
</style>
