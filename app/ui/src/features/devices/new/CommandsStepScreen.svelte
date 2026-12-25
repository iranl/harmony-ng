<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconTile from '../../../lib/components/IconTile.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import WizardFrame from '../../../lib/components/WizardFrame.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { fillPattern } from '../../../lib/router/match';
  import { getRouter } from '../../../lib/router/router.svelte';
  import type { ScreenProps } from '../../../lib/router/routes';
  import { appInventory } from '../../../lib/services/app-hub';
  import type { InventoryStore } from '../../../lib/services/inventory.svelte';
  import { useTopBar } from '../../shell/top-bar.svelte';
  import { needsCommands } from '../add/add-command';
  import InventoryGate from '../InventoryGate.svelte';
  import { commandsCards } from './first-commands';
  import { STEP_TITLES, wizardSteps } from './steps';

  /**
   * The last step of a new device that came without commands (docs/UI_DESIGN.md 10.2), at
   * `/devices/new/<type or template>/commands/<id>`: how to add them, each way on its own screen.
   * The device exists, so the earlier steps stay closed. An address that names a device with nothing
   * to add here leads to its Commands tab.
   */
  interface Props extends ScreenProps {
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'load' | 'follow' | 'device'>;
  }

  let { params, inventory = appInventory() }: Props = $props();

  const router = getRouter();
  // svelte-ignore state_referenced_locally
  inventory.follow();

  const device = $derived(inventory.device(params['id'] ?? ''));
  const steps = $derived(wizardSteps(params['start'] === 'template', true));
  const current = $derived(steps.length - 1);

  // The step is a screen of its own: its title, which gets the focus, tells it from the first one.
  useTopBar(() => ({
    title: device ? t('command_add.title_device', { device: device.name }) : undefined,
  }));

  // Asked once, as the step opens: a command added from elsewhere must not move the user later.
  let opened = false;
  $effect(() => {
    if (!device || opened) return;
    opened = true;
    if (!needsCommands(device)) void leave(device.id);
  });

  /** The device's Commands tab takes the wizard's place, so Back never returns to it. */
  function leave(id: string): Promise<void> {
    return router.navigate(fillPattern('/devices/:id/commands', { id }), { replace: true });
  }

  /** Opens an add screen over the Commands tab, where Back and Done then lead. */
  function add(id: string, path: string): void {
    void leave(id);
    void router.navigate(path);
  }
</script>

<InventoryGate {inventory}>
  {#if device}
    <WizardFrame
      label={t('device_new.steps')}
      counter={t('device_new.step_counter', { step: steps.length, total: steps.length })}
      steps={steps.map((id) => ({ id, label: t(STEP_TITLES[id].label) }))}
      {current}
      reachable={current}
      question={t(STEP_TITLES.commands.question)}
      help={t(STEP_TITLES.commands.help, { name: device.name })}
    >
      <ListGroup label={t('device_new.commands_ways')}>
        {#each commandsCards(device) as card (card.path)}
          <ListRow
            title={card.title}
            subtitle={card.help}
            chevron
            onclick={() => add(device.id, card.path)}
          >
            {#snippet leading()}
              <IconTile>
                {#snippet icon()}<Icon paths={card.icon} />{/snippet}
              </IconTile>
            {/snippet}
          </ListRow>
        {/each}
      </ListGroup>

      {#snippet actions()}
        <Button variant="outlined" onclick={() => void leave(device.id)}>
          {t('device_new.commands_later')}
        </Button>
      {/snippet}
    </WizardFrame>
  {:else}
    <EmptyState message={t('devices.not_found')} />
  {/if}
</InventoryGate>
