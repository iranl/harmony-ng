<script lang="ts">
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import RadioGroup from '../../lib/components/RadioGroup.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
  import { t } from '../../lib/i18n/index.svelte';
  import { appHubHttp, appInventory } from '../../lib/services/app-hub';
  import { saveCommandClass } from '../../lib/services/commands';
  import type { HubHttpClient } from '../../lib/services/http';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { CommandClass, Device, DeviceCommand } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';
  import { holdClassOf, holdClassOptions } from './devices';

  /**
   * How a held key repeats a command (docs/API.md 3.5, `commandClass`), for administrators: the
   * sheet is open while `command` is set.
   */
  interface Props {
    device: Device;
    command: DeviceCommand | null;
    onclose: () => void;
    http?: Pick<HubHttpClient, 'post'>;
    inventory?: Pick<InventoryStore, 'load'>;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let {
    device,
    command,
    onclose,
    http = appHubHttp,
    inventory = appInventory(),
    snackbar = appSnackbar(),
  }: Props = $props();

  // Each command opens with its own value and no error of the previous one.
  let holdClass = $derived<CommandClass>(holdClassOf(command));
  let error = $derived.by(() => {
    void command;
    return '';
  });
  let saving = $state(false);

  async function save(edited: DeviceCommand): Promise<void> {
    saving = true;
    error = '';
    try {
      await saveCommandClass(http, device.id, edited, holdClass);
      onclose();
      snackbar.show(t('commands.saved'));
      void inventory.load();
    } catch (failure) {
      error = errorMessage(failure);
    } finally {
      saving = false;
    }
  }
</script>

<Sheet
  open={command !== null}
  title={command ? `${t('commands.edit_behavior')}: ${command.name}` : t('commands.edit_behavior')}
  closeLabel={t('actions.close')}
  {onclose}
>
  {#if command}
    {@const edited = command}
    <div class="stack">
      {#if error}<Banner tone="error" message={error} />{/if}
      <RadioGroup
        label={t('commands.hold_class_label')}
        options={holdClassOptions()}
        bind:value={holdClass}
      />
      <div class="footer">
        <Button variant="outlined" onclick={onclose}>{t('actions.cancel')}</Button>
        <Button loading={saving} onclick={() => void save(edited)}>{t('actions.save')}</Button>
      </div>
    </div>
  {/if}
</Sheet>

<style>
  .stack {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .footer {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
  }
</style>
