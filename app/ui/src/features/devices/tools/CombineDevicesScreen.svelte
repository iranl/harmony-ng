<script lang="ts">
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { appSnackbar, type SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import { getRouter } from '../../../lib/router/router.svelte';
  import { appHubHttp, appInventory } from '../../../lib/services/app-hub';
  import { backupFileText, exportBackup } from '../../../lib/services/backup';
  import {
    COMBINE_MAX,
    COMBINE_MIN,
    COMBINE_NAME_MAX,
    combinable,
    combineDevices,
    type CombineResult,
  } from '../../../lib/services/device-combine';
  import { hubUnreachable, type HubHttpClient } from '../../../lib/services/http';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import { errorMessage } from '../../../lib/util/errors';
  import { saveFile as browserSave } from '../../settings/backup/save-file';
  import InventoryGate from '../InventoryGate.svelte';

  /**
   * Combine devices (docs/API.md 3.11, docs/UI_INVENTORY.md 7.1.07): devices ticked in order become
   * one new Combined device. A backup comes first, then a preview of what moves, then the combine;
   * the Hub changes everything or nothing.
   */
  interface Props {
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow'>;
    snackbar?: Pick<SnackbarService, 'show'>;
    saveFile?: (name: string, text: string) => void;
  }

  let {
    http = appHubHttp,
    inventory = appInventory(),
    snackbar = appSnackbar(),
    saveFile = browserSave,
  }: Props = $props();

  const router = getRouter();
  // svelte-ignore state_referenced_locally
  inventory.follow();

  /** The ticked devices, in the order they were ticked: the first one's settings lead. */
  let chosen = $state<string[]>([]);
  let name = $state('');
  /** The name filled in from the first device; a name typed over it stays. */
  let autoName = '';
  let backedUp = $state(false);
  let backingUp = $state(false);
  let busy = $state(false);
  let preview = $state<CombineResult | null>(null);
  /** The name the preview was made for: one typed after it needs a new preview. */
  let previewName = $state('');
  let error = $state('');
  /** The combine got no answer: the Hub may have done it. */
  let unknown = $state('');
  let confirming = $state(false);

  const devices = $derived((inventory.devices ?? []).filter(combinable));
  const byId = $derived(new Map(devices.map((device) => [device.id, device])));
  const nameBytes = $derived(new TextEncoder().encode(name.trim()).length);
  const ready = $derived(
    chosen.length >= COMBINE_MIN && name.trim() !== '' && nameBytes <= COMBINE_NAME_MAX,
  );
  const shown = $derived(preview && previewName === name.trim() ? preview : null);

  function toggle(id: string, checked: boolean): void {
    chosen = checked
      ? [...chosen.filter((each) => each !== id), id]
      : chosen.filter((each) => each !== id);
    const next = chosen.length ? (byId.get(chosen[0])?.name ?? '') : '';
    if (name === autoName) name = next;
    autoName = next;
    preview = null;
    error = '';
    unknown = '';
  }

  async function backup(): Promise<void> {
    backingUp = true;
    try {
      const value = await exportBackup(http, 'bundle', true);
      saveFile('harmony_backup_bundle_with_passwords.json', backupFileText(value));
      backedUp = true;
    } catch (failure) {
      snackbar.show(t('backup.download_failed', { error: errorMessage(failure) }));
    } finally {
      backingUp = false;
    }
  }

  async function run(asPreview: boolean): Promise<void> {
    busy = true;
    error = '';
    unknown = '';
    const asked = name.trim();
    try {
      const result = await combineDevices(http, chosen, asked, asPreview);
      if (asPreview) {
        preview = result;
        previewName = asked;
        return;
      }
      snackbar.show(t('combine.done', { name: result.device.name }));
      await inventory.load().catch(() => undefined);
      void router.navigate(`/devices/${encodeURIComponent(result.id)}`);
    } catch (failure) {
      preview = null;
      if (!asPreview && hubUnreachable(failure)) {
        unknown = errorMessage(failure);
        chosen = [];
        await inventory.load().catch(() => undefined);
      } else {
        error = errorMessage(failure);
      }
    } finally {
      busy = false;
      confirming = false;
    }
  }

  function deviceName(id: string): string {
    return byId.get(id)?.name ?? id;
  }
</script>

<div class="screen">
  <p class="intro">{t('combine.intro')}</p>

  <Banner
    tone={backedUp ? 'info' : 'warning'}
    message={t(backedUp ? 'combine.backup_done' : 'combine.backup_first')}
  />
  <div class="row">
    <Button variant="tonal" onclick={() => void backup()} disabled={backingUp}>
      {t('combine.backup')}
    </Button>
  </div>

  <InventoryGate {inventory}>
    <fieldset class="checklist" aria-labelledby="combine-devices-label">
      <SectionLabel label={t('combine.devices')} id="combine-devices-label" />
      <p class="note">{t('combine.order_note', { max: COMBINE_MAX })}</p>
      <ul>
        {#each devices as device (device.id)}
          {@const place = chosen.indexOf(device.id)}
          <li>
            <label>
              <input
                type="checkbox"
                checked={place >= 0}
                disabled={busy || (place < 0 && chosen.length >= COMBINE_MAX)}
                onchange={(event) => toggle(device.id, event.currentTarget.checked)}
              />
              <span class="name">{device.name}</span>
              {#if place >= 0}<span class="place">{place + 1}</span>{/if}
            </label>
          </li>
        {/each}
      </ul>
    </fieldset>

    <TextField
      label={t('combine.name')}
      bind:value={name}
      error={nameBytes > COMBINE_NAME_MAX ? t('combine.name_long') : undefined}
    />

    {#if error}<Banner tone="error" message={t('combine.refused', { error })} />{/if}
    {#if unknown}<Banner tone="warning" message={t('combine.unknown', { error: unknown })} />{/if}

    <div class="row">
      <Button variant="tonal" onclick={() => void run(true)} disabled={!ready || busy}>
        {t('combine.preview')}
      </Button>
      <Button onclick={() => (confirming = true)} disabled={!ready || busy || !shown}>
        {t('combine.combine')}
      </Button>
    </div>

    {#if shown}
      <section aria-labelledby="combine-preview-label">
        <SectionLabel label={t('combine.preview_title')} id="combine-preview-label" />
        <ListGroup labelledby="combine-preview-label">
          <ListRow
            title={shown.device.name}
            subtitle={t('combine.new_device', {
              commands: String(shown.device.commands?.length ?? 0),
              transports: (shown.device.transports ?? []).join(', ').toUpperCase(),
            })}
          />
          <ListRow
            title={t('combine.moves', {
              activities: String(shown.activities),
              devices: String(shown.devices),
              maps: String(shown.maps.length),
            })}
          />
          {#if shown.inputSteps}
            <ListRow title={t('combine.input_steps', { count: String(shown.inputSteps) })} />
          {/if}
          {#if shown.powerSteps}
            <ListRow title={t('combine.power_steps', { count: String(shown.powerSteps) })} />
          {/if}
          {#each shown.renamed as rename, index (`${index}/${rename.deviceId}/${rename.from}`)}
            <ListRow
              title={t('combine.renamed', { from: rename.from, to: rename.to })}
              subtitle={deviceName(rename.deviceId)}
            />
          {/each}
          {#each shown.inputs ?? [] as rename, index (`${index}/${rename.deviceId}/${rename.from}`)}
            <ListRow
              title={t('combine.input_renamed', { from: rename.from, to: rename.to })}
              subtitle={deviceName(rename.deviceId)}
            />
          {/each}
        </ListGroup>
      </section>
    {/if}
  </InventoryGate>
</div>

<Dialog
  open={confirming}
  title={t('combine.confirm_title', { count: chosen.length })}
  message={t('combine.confirm_message', { names: chosen.map(deviceName).join(', ') })}
  confirmLabel={t('combine.combine')}
  cancelLabel={t('actions.cancel')}
  confirmDisabled={busy}
  onconfirm={() => void run(false)}
  oncancel={() => (confirming = false)}
/>

<style>
  .screen {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .intro,
  .note {
    margin: 0;
    color: var(--text-muted);
  }

  .row {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .checklist {
    margin: 0;
    padding: 0;
    border: 0;
    min-width: 0;
  }

  ul {
    margin: var(--space-2) 0 0;
    padding: var(--space-1) 0;
    border-radius: var(--radius-card);
    background: var(--card);
    list-style: none;
  }

  label {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: var(--touch-min);
    padding: 0 var(--space-4);
    color: var(--text);
    cursor: pointer;
  }

  .name {
    flex: 1;
  }

  .place {
    min-width: 1.5rem;
    border-radius: 999px;
    background: var(--primary);
    color: var(--on-primary);
    font-size: var(--size-label);
    text-align: center;
  }

  input {
    width: 20px;
    height: 20px;
    margin: 0;
    accent-color: var(--primary);
  }

  label:focus-within {
    box-shadow: var(--focus-ring);
  }
</style>
