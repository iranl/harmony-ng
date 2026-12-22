<script lang="ts">
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { irProtocol } from '../command-codes';
  import { necHex, necHexKeycode } from './nec';
  import Button from '../../../lib/components/Button.svelte';
  import CodeBlock from '../../../lib/components/CodeBlock.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { CommandFields } from '../../../lib/services/commands';
  import {
    learnedCodeStats,
    type LearnedCode,
    type RemoteLearnedCode,
  } from '../../../lib/services/ir';
  import type { Device } from '../../../lib/services/types';
  import { nameKey, type TransportChoice } from '../devices';
  import { nameInSlot } from './add-command';
  import CreatorStatus from './CreatorStatus.svelte';
  import { CreatorRequest } from './request.svelte';

  /**
   * Learns a command from its remote (UI_INVENTORY 7.4.01, legacy `#addModeLearn`): the Hub's
   * receiver records one press as raw timings, shown with its carrier, frames and length; the
   * code is sent once to try it, and saved under a name. Automatic keeps the press as it was
   * learned; the other formats store it as a Harmony keycode, an NEC value or edited timings.
   * Codes learned on a screen remote (its Settings > System > Learn infrared) wait in the Hub's
   * inbox: one picked fills the same form, and leaves the inbox once it is saved.
   */
  interface Props {
    device: Device;
    choice: TransportChoice;
    learn: () => Promise<LearnedCode>;
    test: (code: string) => Promise<string>;
    add: (fields: CommandFields) => Promise<string>;
    /** The inbox of codes learned on the remotes (`GET /api/ir-learned`); none: not shown. */
    remoteCodes?: () => Promise<RemoteLearnedCode[]>;
    /** Takes a saved code out of the inbox. */
    forgetRemote?: (id: string) => Promise<unknown>;
  }

  let { device, choice, learn, test, add, remoteCodes, forgetRemote }: Props = $props();

  let inbox = $state.raw<RemoteLearnedCode[]>([]);
  /** The inbox code in the form, taken out of the inbox when it is saved. */
  let fromRemote = $state<string | null>(null);

  async function loadInbox(): Promise<void> {
    if (!remoteCodes) return;
    try {
      inbox = await remoteCodes();
    } catch {
      inbox = []; // a user without the admin role, or an older Hub: no list
    }
  }

  $effect(() => {
    void loadInbox();
  });

  function pick(entry: RemoteLearnedCode): void {
    const code = learnedCodeStats(entry.code);
    learned = code;
    raw = code.raw;
    nec = necHex(raw);
    compact = necHexKeycode(nec);
    format = 'auto';
    fromRemote = entry.id;
  }

  function learnedAt(entry: RemoteLearnedCode): string {
    return new Date(entry.learnedAt * 1000).toLocaleString();
  }

  let name = $state('');
  let learned = $state.raw<LearnedCode | null>(null);
  let format = $state('auto');
  let nec = $state('');
  let compact = $state('');
  let raw = $state('');
  /** What Test and Save use: nothing until a press was learned (a typed code is the Paste tab's). */
  const selected = $derived(
    !learned
      ? ''
      : format === 'nec'
        ? necHexKeycode(nec)
        : format === 'keycode'
          ? irProtocol(compact.trim()) === 'keycode'
            ? compact.trim()
            : ''
          : format === 'raw'
            ? irProtocol(raw.trim()) === 'raw'
              ? raw.trim()
              : ''
            : learned.raw,
  );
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
      fromRemote = null;
      learned = code;
      raw = code.raw;
      nec = necHex(raw);
      compact = necHexKeycode(nec);
      return t('command_add.learned', {
        count: code.frames ?? 1,
        ms: Math.round((code.duration_us ?? 0) / 1000),
        khz: ((code.carrier_hz ?? 0) / 1000).toFixed(1),
      });
    });
  }

  async function save(): Promise<void> {
    checked = true;
    if (nameProblem || !selected) return;
    const fields = { name: name.trim(), raw: selected };
    if (await request.run(() => add(fields))) {
      const used = fromRemote;
      name = '';
      learned = null;
      fromRemote = null;
      checked = false;
      if (used && forgetRemote) {
        await forgetRemote(used).catch(() => undefined);
        inbox = inbox.filter((entry) => entry.id !== used);
      }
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
  {#if inbox.length}
    <section class="inbox" aria-label={t('command_add.remote_learned')}>
      <div class="inbox-head">
        <span class="label">{t('command_add.remote_learned')}</span>
        <Button variant="text" size="small" onclick={() => void loadInbox()}>
          {t('command_add.remote_learned_refresh')}
        </Button>
      </div>
      <ul>
        {#each inbox as entry (entry.id)}
          <li>
            <span>
              {t('command_add.remote_learned_item', { slot: entry.slot, time: learnedAt(entry) })}
            </span>
            <Button
              variant={fromRemote === entry.id ? 'filled' : 'outlined'}
              size="small"
              onclick={() => pick(entry)}
            >
              {t('command_add.remote_learned_use')}
            </Button>
          </li>
        {/each}
      </ul>
    </section>
  {/if}
  <TextField
    label={t('commands.name_label')}
    error={nameProblem ? t(nameProblem) : undefined}
    autocomplete="off"
    bind:value={name}
  />
  {#if learned}
    <SelectField
      label={t('command_add.learn_format')}
      bind:value={format}
      options={[
        { value: 'auto', label: t('command_add.learn_format_auto') },
        { value: 'keycode', label: t('command_add.learn_format_keycode') },
        { value: 'nec', label: t('command_add.learn_format_nec') },
        { value: 'raw', label: t('command_add.learn_format_raw') },
      ]}
    />
    {#if format === 'nec' || (format === 'auto' && nec)}
      <TextField
        label={t('command_add.learn_format_hex')}
        code
        bind:value={nec}
        disabled={format === 'auto'}
        placeholder="20DF10EF"
      />
    {/if}
    {#if format === 'keycode' || (format === 'auto' && compact)}
      <TextField
        label={t('command_add.learn_format_compact')}
        code
        bind:value={compact}
        disabled={format === 'auto'}
      />
    {/if}
    {#if format === 'raw'}
      <TextField label={t('command_add.learn_format_raw')} rows={3} code bind:value={raw} />
    {/if}
    {#if (format === 'nec' || format === 'keycode') && !necHex(learned.raw)}
      <p class="note" role="status">{t('command_add.learn_format_not_nec')}</p>
    {/if}
    <CodeBlock label={t('command_add.learn_code')} text={learned.raw} />
  {:else if checked}
    <p class="problem">{t('command_add.learn_first')}</p>
  {/if}
  <CreatorStatus {request} />
  <div class="actions">
    <Button variant={learned ? 'outlined' : 'filled'} disabled={request.busy} onclick={listen}>
      {t(learned ? 'command_add.learn_again' : 'command_add.learn_start')}
    </Button>
    {#if selected}
      {@const code = selected}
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

  .inbox {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .inbox-head,
  .inbox li {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
  }

  .inbox ul {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    margin: 0;
    padding: 0;
    list-style: none;
  }

  .inbox .label {
    font-size: var(--size-label);
    color: var(--text-variant);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-2);
  }
</style>
