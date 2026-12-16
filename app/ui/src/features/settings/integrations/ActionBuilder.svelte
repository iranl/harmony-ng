<script lang="ts">
  import arrowDown from '@phosphor-icons/core/assets/regular/arrow-down.svg?raw';
  import arrowUp from '@phosphor-icons/core/assets/regular/arrow-up.svg?raw';
  import trash from '@phosphor-icons/core/assets/regular/trash.svg?raw';
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import CodeBlock from '../../../lib/components/CodeBlock.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { appInventory } from '../../../lib/services/app-hub';
  import { commandOf } from '../../../lib/services/devices';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import { ACTION_LIMITS, actionYaml, moveItem } from './home-assistant';

  /**
   * The Home Assistant action builder (docs/UI_INVENTORY.md 12.04): a device, a queue of its
   * commands and their timing make one automation step that calls `script.harmony_send_command`.
   * "Test on the Hub" sends the same commands with the same timing over the socket.
   */
  interface Props {
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'follow' | 'load'>;
    hub?: Pick<HubStore, 'sendCommand'>;
  }

  let { inventory = appInventory(), hub = getHub() }: Props = $props();

  untrack(() => inventory).follow();

  let deviceId = $state('');
  let command = $state('');
  let queue = $state<string[]>([]);
  let delaySecs = $state(0.4);
  let holdSecs = $state(0);
  let repeats = $state(1);
  let indent = $state(true);
  let byId = $state(true);
  let testing = $state(false);

  const devices = $derived(
    [...(inventory.devices ?? [])].sort((a, b) => a.name.localeCompare(b.name)),
  );
  const device = $derived(devices.find((d) => d.id === deviceId) ?? devices[0]);
  // A Combined device can hold one name on several transports (docs/API.md 3.10): `send_command`
  // names a command, so each name is offered once.
  const commandNames = $derived([
    ...new Set(device ? device.commands.map((c) => commandOf(c).name) : []),
  ]);
  const chosenCommand = $derived(commandNames.includes(command) ? command : commandNames[0]);
  // A Home Assistant device is found by id only (docs/API.md 8.1): its name would be refused.
  const namedById = $derived(byId || device?.type === 'HomeAssistant');

  const yaml = $derived(
    device && queue.length
      ? actionYaml({
          deviceId: device.id,
          deviceName: device.name,
          commands: queue,
          delaySecs,
          holdSecs,
          repeats,
          indent,
          byId: namedById,
        })
      : '',
  );

  const arrowUpPaths = phosphorPaths(arrowUp);
  const arrowDownPaths = phosphorPaths(arrowDown);
  const trashPaths = phosphorPaths(trash);

  function chooseDevice(id: string): void {
    deviceId = id;
    // A queue holds one device's commands.
    queue = [];
  }

  function add(): void {
    if (chosenCommand && queue.length < ACTION_LIMITS.commands) queue = [...queue, chosenCommand];
  }

  async function test(): Promise<void> {
    if (!device || !queue.length) return;
    testing = true;
    try {
      const ack = await hub.sendCommand({
        deviceId: device.id,
        command: queue,
        num_repeats: repeats,
        delay_secs: delaySecs,
        hold_secs: holdSecs,
      });
      appSnackbar().show(
        ack.ok ? t('ha.test_sent') : t('ha.test_failed', { error: ack.error ?? '' }),
      );
    } catch (error) {
      appSnackbar().show(
        t('ha.test_failed', { error: error instanceof Error ? error.message : '' }),
      );
    } finally {
      testing = false;
    }
  }
</script>

<SectionLabel label={t('ha.builder')} />
<p class="hint">{t('ha.builder_hint')}</p>

{#if inventory.devices === null}
  <p class="hint" role={inventory.error ? 'alert' : 'status'}>
    {inventory.error ? t('ha.devices_failed') : t('app.loading')}
  </p>
  {#if inventory.error}
    <Button variant="text" onclick={() => void inventory.load()}>{t('actions.retry')}</Button>
  {/if}
{:else if !devices.length}
  <p class="hint">{t('ha.no_devices')}</p>
{:else}
  <div class="fields">
    <SelectField
      label={t('ha.device')}
      options={devices.map((d) => ({ value: d.id, label: d.name || d.id }))}
      value={device?.id}
      onchange={chooseDevice}
    />
    <div>
      <SelectField
        label={t('ha.command')}
        options={commandNames.map((name) => ({ value: name, label: name }))}
        value={chosenCommand}
        disabled={!commandNames.length}
        hint={commandNames.length ? undefined : t('ha.no_commands')}
        onchange={(name) => (command = name)}
      />
      <div class="actions">
        <Button
          size="small"
          variant="tonal"
          disabled={!chosenCommand || queue.length >= ACTION_LIMITS.commands}
          onclick={add}
        >
          {t('ha.add')}
        </Button>
      </div>
    </div>
  </div>

  <SectionLabel label={t('ha.queue', { count: queue.length })} id="ha-queue-label" level={3} />
  {#if queue.length}
    <ListGroup labelledby="ha-queue-label">
      {#each queue as name, index (index)}
        <ListRow title={name} subtitle={t('ha.step', { step: index + 1 })}>
          {#snippet trailing()}
            <IconButton
              variant="ghost"
              aria-label={t('ha.move_up', { name })}
              disabled={index === 0}
              onclick={() => (queue = moveItem(queue, index, -1))}
            >
              {#snippet icon()}<Icon paths={arrowUpPaths} />{/snippet}
            </IconButton>
            <IconButton
              variant="ghost"
              aria-label={t('ha.move_down', { name })}
              disabled={index === queue.length - 1}
              onclick={() => (queue = moveItem(queue, index, 1))}
            >
              {#snippet icon()}<Icon paths={arrowDownPaths} />{/snippet}
            </IconButton>
            <IconButton
              variant="ghost"
              aria-label={t('ha.remove', { name })}
              onclick={() => (queue = queue.filter((_, i) => i !== index))}
            >
              {#snippet icon()}<Icon paths={trashPaths} />{/snippet}
            </IconButton>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
    <div class="actions">
      <Button variant="text" onclick={() => (queue = [])}>{t('ha.clear')}</Button>
    </div>
  {:else}
    <p class="hint">{t('ha.queue_empty')}</p>
  {/if}

  <div class="timing">
    <Stepper
      label={t('ha.delay')}
      hint={t('ha.delay_hint')}
      decrementLabel={t('ha.delay_less')}
      incrementLabel={t('ha.delay_more')}
      min={0}
      max={ACTION_LIMITS.delaySecs}
      step={0.1}
      bind:value={delaySecs}
    />
    <Stepper
      label={t('ha.hold')}
      hint={t('ha.hold_hint')}
      decrementLabel={t('ha.hold_less')}
      incrementLabel={t('ha.hold_more')}
      min={0}
      max={ACTION_LIMITS.holdSecs}
      step={0.1}
      bind:value={holdSecs}
    />
    <Stepper
      label={t('ha.repeats')}
      decrementLabel={t('ha.repeats_less')}
      incrementLabel={t('ha.repeats_more')}
      min={1}
      max={ACTION_LIMITS.repeats}
      bind:value={repeats}
    />
  </div>
  <div class="switches">
    <SwitchRow label={t('ha.indent')} description={t('ha.indent_hint')} bind:checked={indent} />
    <SwitchRow
      label={t('ha.by_id')}
      description={t('ha.by_id_hint')}
      disabled={device?.type === 'HomeAssistant'}
      bind:checked={() => namedById, (on) => (byId = on)}
    />
  </div>

  {#if yaml}
    <CodeBlock
      label={t('ha.yaml')}
      text={yaml}
      copy={{ label: t('ha.copy'), done: t('ha.copied'), failed: t('ha.copy_failed') }}
    />
    <div class="actions">
      <Button variant="tonal" loading={testing} onclick={() => void test()}>
        {t('ha.test')}
      </Button>
    </div>
  {/if}
{/if}

<style>
  .fields {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    margin-top: var(--space-3);
  }

  .timing {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(min(11rem, 100%), 1fr));
    gap: var(--space-4);
    margin-top: var(--space-4);
  }

  .switches {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    margin-top: var(--space-4);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
    margin-top: var(--space-2);
  }

  .hint {
    margin: var(--space-2) 0 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.4;
  }
</style>
