<script lang="ts">
  import { onMount } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { showFailure, type SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import {
    getBtAdapters,
    saveBtAdapters,
    type BluetoothHttp,
  } from '../../../lib/services/bluetooth';
  import {
    BT_ROLES,
    type BtAdaptersConfig,
    type BtAdaptersInfo,
  } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import {
    BT_ADAPTERS_MAX,
    adapterName,
    adaptersConfig,
    adaptersShown,
    addAdapter,
    canPage,
    isAdaptersInfo,
    removeAdapter,
    sameAdapters,
    setLabel,
    setRole,
    unlistedAdapters,
  } from './bt-adapters';

  /**
   * Settings, Bluetooth, adapters (docs/API.md 6.10): with a second adapter plugged in or
   * configured, which adapter does which job. Shown only then; saving restarts Bluetooth.
   */
  interface Props {
    http: BluetoothHttp;
    snackbar: Pick<SnackbarService, 'show'>;
  }

  let { http, snackbar }: Props = $props();

  let info = $state.raw<BtAdaptersInfo | null>(null);
  let config = $state.raw<BtAdaptersConfig | null>(null);
  let saving = $state(false);

  const stored = $derived(info ? adaptersConfig(info) : null);
  const dirty = $derived(Boolean(config && stored && !sameAdapters(config, stored)));
  const unlisted = $derived(config && info ? unlistedAdapters(config, info.present) : []);
  const options = $derived(
    (config?.adapters ?? []).map((each) => ({ value: each.id, label: adapterName(each) })),
  );

  async function load(): Promise<void> {
    try {
      const next = await getBtAdapters(http);
      if (!isAdaptersInfo(next)) return;
      info = next;
      config = adaptersConfig(next);
    } catch {
      // an older Hub without the route: nothing to show
      info = null;
    }
  }

  /** What the row says of an adapter: its address or hciN, and whether its Bluetooth runs. */
  function detail(id: string): string {
    const live = info?.adapters.find((each) => each.id === id);
    const own = config?.adapters.find((each) => each.id === id);
    const where = [own?.addr ?? live?.local_addr, own?.hci].filter(Boolean).join(' · ');
    const state = live ? t(live.running ? 'bt_adapters.running' : 'bt_adapters.stopped') : '';
    return [where, state].filter(Boolean).join(' · ');
  }

  async function save(): Promise<void> {
    if (!config) return;
    saving = true;
    try {
      await saveBtAdapters(http, config);
      snackbar.show(t('bt_adapters.saved'));
      await load();
    } catch (error) {
      showFailure(snackbar, t('bt_adapters.failed', { error: errorMessage(error) }));
    } finally {
      saving = false;
    }
  }

  onMount(() => void load());
</script>

{#if config && adaptersShown(info)}
  <section aria-labelledby="bt-adapters">
    <SectionLabel label={t('bt_adapters.title')} id="bt-adapters" />
    <p class="help">{t('bt_adapters.intro')}</p>
    <ListGroup labelledby="bt-adapters">
      {#each config.adapters as adapter (adapter.id)}
        <ListRow title={adapterName(adapter)} subtitle={detail(adapter.id)}>
          {#snippet trailing()}
            {#if adapter.id !== 'default'}
              <Button
                size="small"
                variant="text"
                onclick={() => (config = removeAdapter(config!, adapter.id))}
              >
                {t('bt_adapters.remove')}
              </Button>
            {/if}
          {/snippet}
        </ListRow>
        <li class="field">
          <TextField
            label={t('bt_adapters.label')}
            maxlength={32}
            value={adapter.label ?? ''}
            placeholder={adapter.id === 'default' ? t('bt_adapters.default_label') : adapter.id}
            oninput={(event: Event) =>
              (config = setLabel(
                config!,
                adapter.id,
                (event.currentTarget as HTMLInputElement).value,
              ))}
          />
        </li>
      {/each}
      {#each unlisted as found (found.hci)}
        <ListRow
          title={t('bt_adapters.found', { hci: found.hci, bus: found.bus })}
          subtitle={found.addr}
        >
          {#snippet trailing()}
            <Button
              size="small"
              variant="tonal"
              disabled={config!.adapters.length >= BT_ADAPTERS_MAX}
              onclick={() => (config = addAdapter(config!, found))}
            >
              {t('bt_adapters.add')}
            </Button>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>

    <SectionLabel label={t('bt_adapters.roles')} id="bt-adapter-roles" level={3} />
    <ListGroup labelledby="bt-adapter-roles">
      {#each BT_ROLES as role (role)}
        <li class="field">
          <SelectField
            label={t(`bt_adapters.role_${role}`)}
            {options}
            value={config.roles[role]}
            hint={role === 'page' && canPage(info, config.roles.page) === false
              ? t('bt_adapters.page_unsupported')
              : undefined}
            onchange={(id) => (config = setRole(config!, role, id))}
          />
        </li>
      {/each}
    </ListGroup>
    <div class="actions">
      <Button size="small" disabled={!dirty || saving} onclick={() => void save()}>
        {t('bt_adapters.save')}
      </Button>
      {#if dirty}
        <Button size="small" variant="text" onclick={() => (config = stored)}>
          {t('actions.cancel')}
        </Button>
      {/if}
    </div>
  </section>
{/if}

<style>
  li {
    list-style: none;
  }

  .field {
    padding: var(--space-2) var(--space-4) var(--space-3);
  }

  .help {
    margin: 0 0 var(--space-2);
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.5;
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
    margin-block: var(--space-3) var(--space-5);
  }
</style>
