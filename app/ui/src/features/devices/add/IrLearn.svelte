<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import CodeBlock from '../../../lib/components/CodeBlock.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { CommandFields } from '../../../lib/services/commands';
  import type { LearnedCode } from '../../../lib/services/ir';
  import type { Device } from '../../../lib/services/types';
  import { nameKey, type TransportChoice } from '../devices';
  import { nameInSlot } from './add-command';
  import CreatorStatus from './CreatorStatus.svelte';
  import { CreatorRequest } from './request.svelte';

  /**
   * Learns a command from its remote (UI_INVENTORY 7.4.01, legacy `#addModeLearn`): the Hub's
   * receiver records one press as raw timings, shown with its carrier, frames and length; the
   * code is sent once to try it, and saved under a name.
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    learn: () => Promise<LearnedCode>;
    test: (code: string) => Promise<string>;
    add: (fields: CommandFields) => Promise<string>;
  }

  let { device, choice, learn, test, add }: Props = $props();

  let name = $state('');
  let learned = $state.raw<LearnedCode | null>(null);
  let checked = $state(false);
  const request = new CreatorRequest();
  const router = getRouter();
  const nameProblem = $derived.by((): MessageKey | null => {
    if (!checked) return null;
    if (nameKey(name) === '') return 'commands.name_required';
    return nameInSlot(device, choice, name) ? 'commands.name_taken' : null;
  });
  guardUnsavedChanges(() => name.trim() !== '' || learned !== null);

  function listen(): void {
    void request.run(async () => {
      const code = await learn();
      learned = code;
      return t('command_add.learned', {
        count: code.frames ?? 1,
        ms: Math.round((code.duration_us ?? 0) / 1000),
        khz: ((code.carrier_hz ?? 0) / 1000).toFixed(1),
      });
    });
  }

  async function save(): Promise<void> {
    checked = true;
    if (nameProblem || !learned) return;
    const fields = { name: name.trim(), raw: learned.raw };
    if (await request.run(() => add(fields))) {
      name = '';
      learned = null;
      checked = false;
      if (router.leavePending) router.confirmLeave();
    }
  }
</script>

<form
  onsubmit={(event) => {
    event.preventDefault();
    void save();
  }}
>
  <p class="note">{t('command_add.learn_hint')}</p>
  <TextField
    label={t('commands.name_label')}
    error={nameProblem ? t(nameProblem) : undefined}
    autocomplete="off"
    bind:value={name}
  />
  {#if learned}
    <CodeBlock label={t('command_add.learn_code')} text={learned.raw} />
  {:else if checked}
    <p class="problem">{t('command_add.learn_first')}</p>
  {/if}
  <CreatorStatus {request} />
  <div class="actions">
    <Button variant={learned ? 'outlined' : 'filled'} disabled={request.busy} onclick={listen}>
      {t(learned ? 'command_add.learn_again' : 'command_add.learn_start')}
    </Button>
    {#if learned}
      {@const code = learned.raw}
      <Button
        variant="outlined"
        disabled={request.busy}
        onclick={() => void request.run(() => test(code))}
      >
        {t('commands.test')}
      </Button>
      <Button type="submit" loading={request.busy}>{t('actions.save')}</Button>
    {/if}
  </div>
</form>

<style>
  form {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .note,
  .problem {
    margin: 0;
    font-size: var(--size-subtitle);
    color: var(--text-variant);
  }

  .problem {
    color: var(--error);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
  }
</style>
