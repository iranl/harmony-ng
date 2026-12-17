<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import CodeBlock from '../../../lib/components/CodeBlock.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { formatNumber, t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { CommandFields } from '../../../lib/services/commands';
  import type { Device } from '../../../lib/services/types';
  import { nameKey, type TransportChoice } from '../devices';
  import { nameInSlot } from './add-command';
  import CreatorStatus from './CreatorStatus.svelte';
  import { MQTT_ACTIONS, mqttPulseMs, mqttTopic } from './mqtt-topic';
  import { CreatorRequest } from './request.svelte';
  import Suggestions from './Suggestions.svelte';

  /**
   * An MQTT command (UI_INVENTORY 7.4.07, legacy `#addModeMqtt`): a name, picked from common ones
   * or typed, the topic and payload it publishes, a test publish and a save. The command is
   * `G:MQTT:<name>`; the device's template makes its topic (docs/API.md 8.1).
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    /** The Hub's base topic, while it is known. */
    baseTopic: string | null;
    /** Publishes one pulse of the command; resolves to what the status line says. */
    test: (name: string) => Promise<string>;
    add: (fields: CommandFields) => Promise<string>;
  }

  let { device, choice, baseTopic, test, add }: Props = $props();

  let name = $state('');
  let checked = $state(false);
  const request = new CreatorRequest();
  const router = getRouter();
  const topic = $derived(
    mqttTopic(device, baseTopic ?? '{base_topic}', name.trim() || '{command}'),
  );
  const nameProblem = $derived.by((): MessageKey | null => {
    if (!checked) return null;
    if (nameKey(name) === '') return 'commands.name_required';
    return nameInSlot(device, choice, name) ? 'commands.name_taken' : null;
  });
  guardUnsavedChanges(() => name.trim() !== '');

  function publish(): void {
    if (nameKey(name) === '') {
      checked = true;
      return;
    }
    void request.run(() => test(name.trim()));
  }

  async function save(): Promise<void> {
    checked = true;
    if (nameProblem) return;
    const trimmed = name.trim();
    if (await request.run(() => add({ name: trimmed, raw: `G:MQTT:${trimmed}` }))) {
      name = '';
      checked = false;
      // Leaving was asked for while the save ran: nothing is unsaved any more.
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
  <Suggestions
    label={t('command_add.mqtt_actions')}
    names={MQTT_ACTIONS}
    onpick={(picked) => (name = picked)}
  />
  <TextField
    label={t('commands.name_label')}
    error={nameProblem ? t(nameProblem) : undefined}
    autocomplete="off"
    bind:value={name}
  />
  <div class="preview">
    <span class="label">{t('command_add.mqtt_topic')}</span>
    <CodeBlock label={t('command_add.mqtt_topic')} text={topic} />
    <span class="label">
      {t('command_add.mqtt_payload', { ms: formatNumber(mqttPulseMs(device)) })}
    </span>
  </div>
  <CreatorStatus {request} />
  <div class="actions">
    <Button variant="outlined" disabled={request.busy} onclick={publish}>
      {t('command_add.test_publish')}
    </Button>
    <Button type="submit" loading={request.busy}>{t('actions.save')}</Button>
  </div>
</form>

<style>
  form,
  .preview {
    display: flex;
    flex-direction: column;
  }

  form {
    gap: var(--space-3);
  }

  .preview {
    gap: var(--space-1);
  }

  .label {
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
  }
</style>
