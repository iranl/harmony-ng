<script lang="ts">
  import { onMount } from 'svelte';
  import Badge from '../../lib/components/Badge.svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ListRow from '../../lib/components/ListRow.svelte';
  import RadioGroup, { type RadioOption } from '../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import TextField from '../../lib/components/TextField.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import type { RouteParams } from '../../lib/router/match';
  import { appHubHttp } from '../../lib/services/app-hub';
  import type { HubHttpClient } from '../../lib/services/http';
  import type {
    CommandClass,
    Device,
    DeviceCommand,
    Inventory,
    MacroStep,
  } from '../../lib/services/types';

  interface Props {
    params: RouteParams;
    http?: HubHttpClient;
  }

  let { params, http = appHubHttp }: Props = $props();

  const devId = $derived(String(params['id'] ?? ''));

  let device = $state<Device | null>(null);
  let loading = $state(true);
  let saving = $state(false);
  let errorMsg = $state('');
  let statusMsg = $state('');

  // Behavior sheet (commandClass override for non-macro commands)
  let behaviorOpen = $state(false);
  let editCmd = $state<DeviceCommand | null>(null);
  let editClass = $state<CommandClass>('auto');

  // Macro / Sequence builder sheet
  let macroOpen = $state(false);
  let macroId = $state('');
  let macroOldName = $state('');
  let macroName = $state('');
  let macroClass = $state<CommandClass>('auto');
  let macroSteps = $state<MacroStep[]>([]);

  function normalizeCommand(c: DeviceCommand | string): DeviceCommand {
    return typeof c === 'string' ? { name: c } : c;
  }

  const allCommands = $derived<DeviceCommand[]>((device?.commands ?? []).map(normalizeCommand));

  const eligibleMacroTargets = $derived<DeviceCommand[]>(
    allCommands.filter((c) => c.transport !== 'macro' && !c.isMacro),
  );

  const classOptions = $derived<RadioOption[]>([
    { value: 'auto', label: t('commands.hold_class_auto') },
    { value: 'repeatable', label: t('commands.hold_class_repeatable') },
    { value: 'fire_once', label: t('commands.hold_class_fire_once') },
  ]);

  function commandSubtitle(c: DeviceCommand): string {
    const parts: string[] = [];
    if (c.transport === 'macro' || c.isMacro) {
      parts.push(t('commands.macro_badge'));
      parts.push(t('commands.macro_steps_count', { count: c.macroSteps?.length ?? 0 }));
    } else if (c.transport) {
      parts.push(c.transport.toUpperCase());
    }
    if (c.commandClass && c.commandClass !== 'auto') {
      parts.push(
        c.commandClass === 'repeatable'
          ? t('commands.hold_class_repeatable')
          : t('commands.hold_class_fire_once'),
      );
    }
    return parts.join(' · ');
  }

  function stepCommandLabel(c: DeviceCommand): string {
    return c.transport ? `[${c.transport.toUpperCase()}] ${c.name}` : c.name;
  }

  async function load(): Promise<void> {
    loading = true;
    errorMsg = '';
    try {
      const res = await http.get<Inventory>('/api/inventory');
      device = (res?.devices ?? []).find((d) => String(d.id) === devId) ?? null;
    } catch (error) {
      errorMsg = error instanceof Error ? error.message : String(error);
    } finally {
      loading = false;
    }
  }

  async function testCommand(c: DeviceCommand): Promise<void> {
    statusMsg = '';
    errorMsg = '';
    try {
      await http.request('/api/ir-send', {
        method: 'POST',
        body: {
          deviceId: devId,
          command: c.name,
          ...(c.id !== undefined ? { commandId: String(c.id) } : {}),
          ...(c.transport ? { transport: c.transport } : {}),
          ...(c.plugin ? { plugin: c.plugin } : {}),
          cmdAction: 'tap',
        },
      });
      statusMsg = t('commands.sent');
    } catch (error) {
      errorMsg = error instanceof Error ? error.message : String(error);
    }
  }

  function openBehaviorEditor(c: DeviceCommand): void {
    if (c.transport === 'macro' || c.isMacro) {
      openMacroEditor(c);
      return;
    }
    editCmd = c;
    editClass =
      c.commandClass === 'repeatable' || c.commandClass === 'fire_once' ? c.commandClass : 'auto';
    behaviorOpen = true;
  }

  async function saveBehavior(): Promise<void> {
    if (!editCmd) return;
    saving = true;
    errorMsg = '';
    try {
      await http.request('/api/command-save', {
        method: 'POST',
        body: {
          deviceId: devId,
          name: editCmd.name,
          ...(editCmd.id !== undefined ? { commandId: String(editCmd.id) } : {}),
          ...(editCmd.transport ? { transport: editCmd.transport } : {}),
          ...(editCmd.plugin ? { plugin: editCmd.plugin } : {}),
          commandClass: editClass,
        },
      });
      behaviorOpen = false;
      statusMsg = t('commands.saved');
      await load();
    } catch (error) {
      errorMsg = error instanceof Error ? error.message : String(error);
    } finally {
      saving = false;
    }
  }

  function makeCommandStep(tgt: DeviceCommand): MacroStep {
    return {
      type: 'command',
      command: tgt.name,
      ...(tgt.id !== undefined ? { commandId: String(tgt.id) } : {}),
      ...(tgt.transport ? { transport: tgt.transport } : {}),
      ...(tgt.plugin ? { plugin: tgt.plugin } : {}),
      hold: 0,
    };
  }

  function openMacroEditor(c: DeviceCommand | null): void {
    statusMsg = '';
    errorMsg = '';
    macroId = c?.id !== undefined ? String(c.id) : '';
    macroOldName = c?.name ?? '';
    macroName = c?.name ?? '';
    macroClass =
      c?.commandClass === 'repeatable' || c?.commandClass === 'fire_once' ? c.commandClass : 'auto';
    macroSteps = Array.isArray(c?.macroSteps) ? c.macroSteps.map((s) => ({ ...s })) : [];
    if (macroSteps.length === 0 && eligibleMacroTargets.length > 0) {
      macroSteps = [makeCommandStep(eligibleMacroTargets[0])];
    }
    macroOpen = true;
  }

  function addCmdStep(): void {
    if (macroSteps.length >= 32) return;
    const first = eligibleMacroTargets[0];
    if (!first) {
      errorMsg = t('commands.no_base_commands');
      return;
    }
    macroSteps = [...macroSteps, makeCommandStep(first)];
  }

  function addDelayStep(): void {
    if (macroSteps.length >= 32) return;
    macroSteps = [...macroSteps, { type: 'delay', delay: 500 }];
  }

  function moveStep(idx: number, delta: number): void {
    const next = idx + delta;
    if (next < 0 || next >= macroSteps.length) return;
    const copy = [...macroSteps];
    [copy[idx], copy[next]] = [copy[next], copy[idx]];
    macroSteps = copy;
  }

  function removeStep(idx: number): void {
    macroSteps = macroSteps.filter((_, i) => i !== idx);
  }

  function updateStepTarget(idx: number, cmdIdxStr: string): void {
    const tgt = eligibleMacroTargets[Number(cmdIdxStr)];
    if (!tgt) return;
    const prevHold = macroSteps[idx]?.hold ?? 0;
    macroSteps = macroSteps.map((s, i) =>
      i === idx ? { ...makeCommandStep(tgt), hold: prevHold } : s,
    );
  }

  async function saveMacro(andTest = false): Promise<void> {
    const trimmed = macroName.trim();
    if (!trimmed || macroSteps.length === 0) {
      errorMsg = t('commands.need_name_and_step');
      return;
    }
    saving = true;
    errorMsg = '';
    const stepsPayload = macroSteps.map((s) =>
      s.type === 'delay'
        ? { type: 'delay', delay: Math.max(1, Math.min(120000, Number(s.delay) || 500)) }
        : {
            type: 'command',
            command: s.command,
            ...(s.commandId ? { commandId: s.commandId } : {}),
            ...(s.transport ? { transport: s.transport } : {}),
            ...(s.plugin ? { plugin: s.plugin } : {}),
            ...(Number(s.hold) > 0 ? { hold: Math.max(0, Math.min(10000, Number(s.hold))) } : {}),
          },
    );
    try {
      const saved = await http.request<{ commandId?: string }>('/api/command-save', {
        method: 'POST',
        body: {
          deviceId: devId,
          name: trimmed,
          ...(macroOldName ? { oldName: macroOldName } : {}),
          ...(macroId ? { commandId: macroId } : {}),
          transport: 'macro',
          commandClass: macroClass,
          macroSteps: stepsPayload,
        },
      });
      const cid = saved?.commandId ?? macroId;
      if (cid) macroId = cid;
      macroOldName = trimmed;
      if (andTest) {
        await http.request('/api/ir-send', {
          method: 'POST',
          body: {
            deviceId: devId,
            command: trimmed,
            ...(cid ? { commandId: cid } : {}),
            transport: 'macro',
            cmdAction: 'tap',
          },
        });
        statusMsg = t('commands.sent');
      } else {
        macroOpen = false;
        statusMsg = t('commands.saved');
      }
      await load();
    } catch (error) {
      errorMsg = error instanceof Error ? error.message : String(error);
    } finally {
      saving = false;
    }
  }

  async function deleteMacro(): Promise<void> {
    if (!macroOldName) return;
    saving = true;
    errorMsg = '';
    try {
      await http.request('/api/command-delete', {
        method: 'POST',
        body: {
          deviceId: devId,
          command: macroOldName,
          ...(macroId ? { commandId: macroId } : {}),
          transport: 'macro',
        },
      });
      macroOpen = false;
      statusMsg = t('commands.deleted');
      await load();
    } catch (error) {
      errorMsg = error instanceof Error ? error.message : String(error);
    } finally {
      saving = false;
    }
  }

  onMount(() => {
    void load();
  });
</script>

<div class="commands-page" data-device-id={devId}>
  <div class="subpage-header">
    <div>
      <h2 class="subhead">{device?.name ?? t('commands.title')}</h2>
      <p class="muted">{t('commands.title')}</p>
    </div>
    <Button
      size="small"
      onclick={() => openMacroEditor(null)}
      disabled={!device || eligibleMacroTargets.length === 0}
    >
      {t('commands.new_macro')}
    </Button>
  </div>

  {#if errorMsg}
    <Banner tone="error" message={errorMsg} />
  {/if}
  {#if statusMsg}
    <Banner tone="info" message={statusMsg} />
  {/if}

  {#if loading}
    <p class="muted">{t('app.loading')}</p>
  {:else if !device}
    <Banner tone="warning" message={t('commands.not_found')} />
  {:else if allCommands.length === 0}
    <EmptyState message={t('commands.empty')}>
      {#snippet action()}
        <Button onclick={() => openMacroEditor(null)} disabled={eligibleMacroTargets.length === 0}>
          {t('commands.new_macro')}
        </Button>
      {/snippet}
    </EmptyState>
  {:else}
    <ListGroup label={t('commands.title')}>
      {#each allCommands as cmd (cmd.id ?? `${cmd.transport ?? ''}:${cmd.name}`)}
        <ListRow title={cmd.name} subtitle={commandSubtitle(cmd)}>
          {#snippet trailing()}
            <div class="row-actions">
              {#if cmd.transport}
                <Badge label={cmd.transport.toUpperCase()} />
              {/if}
              <Button size="small" variant="tonal" onclick={() => void testCommand(cmd)}>
                {t('commands.test')}
              </Button>
              <Button size="small" variant="outlined" onclick={() => openBehaviorEditor(cmd)}>
                {t('commands.edit')}
              </Button>
            </div>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {/if}

  <Sheet
    open={behaviorOpen}
    title={editCmd
      ? `${t('commands.edit_behavior')}: ${editCmd.name}`
      : t('commands.edit_behavior')}
    closeLabel={t('actions.close')}
    onclose={() => (behaviorOpen = false)}
  >
    <div class="sheet-stack">
      <RadioGroup
        label={t('commands.hold_class_label')}
        options={classOptions}
        bind:value={editClass}
      />
      <div class="sheet-footer">
        <Button variant="outlined" onclick={() => (behaviorOpen = false)}>
          {t('actions.cancel')}
        </Button>
        <Button loading={saving} onclick={() => void saveBehavior()}>{t('actions.save')}</Button>
      </div>
    </div>
  </Sheet>

  <Sheet
    open={macroOpen}
    title={macroOldName ? t('commands.edit_macro') : t('commands.new_macro')}
    closeLabel={t('actions.close')}
    onclose={() => (macroOpen = false)}
  >
    <div class="sheet-stack">
      <TextField
        label={t('commands.macro_name_label')}
        placeholder={t('commands.macro_name_placeholder')}
        bind:value={macroName}
      />

      <RadioGroup
        label={t('commands.hold_class_label')}
        options={classOptions}
        bind:value={macroClass}
      />

      <p class="muted">{t('commands.macro_steps_hint')}</p>

      <div class="step-toolbar">
        <Button size="small" variant="tonal" onclick={addCmdStep}>
          {t('commands.add_cmd_step')}
        </Button>
        <Button size="small" variant="outlined" onclick={addDelayStep}>
          {t('commands.add_delay_step')}
        </Button>
      </div>

      <div class="steps-list">
        {#each macroSteps as step, idx (idx)}
          <div class="step-card">
            <div class="step-head">
              <SectionLabel level={3} label={`#${idx + 1}`} />
              <div class="step-nav">
                <Button
                  size="small"
                  variant="text"
                  disabled={idx === 0}
                  onclick={() => moveStep(idx, -1)}
                >
                  {t('commands.move_up')}
                </Button>
                <Button
                  size="small"
                  variant="text"
                  disabled={idx === macroSteps.length - 1}
                  onclick={() => moveStep(idx, 1)}
                >
                  {t('commands.move_down')}
                </Button>
                <Button size="small" variant="text" onclick={() => removeStep(idx)}>
                  {t('commands.remove')}
                </Button>
              </div>
            </div>

            {#if step.type === 'delay'}
              <TextField
                type="number"
                label={t('commands.delay_ms_label')}
                min={1}
                max={120000}
                step={50}
                value={String(step.delay ?? 500)}
                oninput={(e) => {
                  const raw = (e.currentTarget as HTMLInputElement).value;
                  if (raw.trim() === '') return;
                  const parsed = Number(raw);
                  if (!Number.isFinite(parsed)) return;
                  const val = Math.max(1, Math.min(120000, Math.round(parsed)));
                  macroSteps = macroSteps.map((s, i) => (i === idx ? { ...s, delay: val } : s));
                }}
              />
            {:else}
              {@const selectedTargetIdx = eligibleMacroTargets.findIndex(
                (tgt) =>
                  (step.commandId && String(tgt.id) === step.commandId) ||
                  (!step.commandId &&
                    step.command === tgt.name &&
                    (!step.transport || step.transport === tgt.transport)),
              )}
              <label class="field-label">
                <span>{t('commands.step_command_label')}</span>
                <select
                  class="select-input"
                  value={selectedTargetIdx >= 0 ? String(selectedTargetIdx) : ''}
                  onchange={(e) =>
                    updateStepTarget(idx, (e.currentTarget as HTMLSelectElement).value)}
                >
                  {#each eligibleMacroTargets as tgt, ti (tgt.id ?? `${tgt.transport ?? ''}:${tgt.name}`)}
                    <option value={String(ti)}>
                      {stepCommandLabel(tgt)}
                    </option>
                  {/each}
                </select>
              </label>

              <TextField
                type="number"
                label={t('commands.hold_ms_label')}
                min={0}
                max={10000}
                step={50}
                value={String(step.hold ?? 0)}
                oninput={(e) => {
                  const raw = (e.currentTarget as HTMLInputElement).value;
                  if (raw.trim() === '') return;
                  const parsed = Number(raw);
                  if (!Number.isFinite(parsed)) return;
                  const val = Math.max(0, Math.min(10000, Math.round(parsed)));
                  macroSteps = macroSteps.map((s, i) => (i === idx ? { ...s, hold: val } : s));
                }}
              />
            {/if}
          </div>
        {/each}
      </div>

      <div class="sheet-footer">
        {#if macroOldName}
          <Button variant="text" loading={saving} onclick={() => void deleteMacro()}>
            {t('commands.remove')}
          </Button>
        {/if}
        <Button variant="outlined" loading={saving} onclick={() => void saveMacro(true)}>
          {t('commands.save_and_test')}
        </Button>
        <Button loading={saving} onclick={() => void saveMacro(false)}>
          {t('actions.save')}
        </Button>
      </div>
    </div>
  </Sheet>
</div>

<style>
  .commands-page {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
  .subpage-header {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    flex-wrap: wrap;
  }
  .subhead {
    margin: 0;
    font-size: var(--size-title-lg, 1.25rem);
    font-weight: 600;
  }
  .row-actions {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    flex-wrap: wrap;
  }
  .sheet-stack {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
  .step-toolbar {
    display: flex;
    gap: var(--space-2);
    flex-wrap: wrap;
  }
  .steps-list {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }
  .step-card {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-3);
    border: 1px solid var(--divider);
    border-radius: var(--radius-md);
    background: var(--surface);
  }
  .step-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
  }
  .step-nav {
    display: flex;
    gap: var(--space-1);
    flex-wrap: wrap;
  }
  .sheet-footer {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
    flex-wrap: wrap;
  }
  .field-label {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    font-size: var(--size-label);
    color: var(--text-variant);
  }
  .select-input {
    min-height: 40px;
    padding: 0 var(--space-3);
    border: 1px solid var(--divider);
    border-radius: var(--radius-sm);
    background: var(--surface);
    color: var(--text);
    font: inherit;
  }
  .muted {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body-sm);
  }
</style>
