<script lang="ts">
  import Button from '@ui/lib/components/Button.svelte';
  import FormSheet from '@ui/lib/components/FormSheet.svelte';
  import RadioGroup from '@ui/lib/components/RadioGroup.svelte';
  import TextField from '@ui/lib/components/TextField.svelte';
  import { t } from '@ui/lib/i18n/index.svelte';
  import type { PromptEvent, Reply } from '../lib/backend';
  import { ti } from '../lib/i18n/index.svelte';
  import { scriptText } from '../lib/messages';

  interface Props {
    prompt: PromptEvent;
    /** The sheet's title: the step the prompt belongs to. */
    title: string;
    /** Why the last answer was not sent. */
    error?: string | null;
    onreply: (reply: Reply) => void;
  }

  let { prompt, title, error = null, onreply }: Props = $props();

  let value = $state<string | number | undefined>();
  let missingChoice = $state(false);
  let noButton = $state<HTMLButtonElement>();

  // A new prompt starts from its default; a secret is never kept once sent.
  $effect.pre(() => {
    // A confirm's default is a boolean: see the focus below.
    const offered = typeof prompt.default === 'string' ? prompt.default : undefined;
    value = offered ?? (prompt.kind === 'choice' ? undefined : '');
    missingChoice = false;
  });

  // A confirm offers its default first: Enter answers Yes only when the default is yes. This
  // runs after the sheet has focused its first button (No), and again for each new prompt.
  $effect(() => {
    if (prompt.kind !== 'confirm' || !noButton) return;
    const yes = noButton.form?.querySelector<HTMLButtonElement>('button[type="submit"]');
    (prompt.default === true ? yes : noButton)?.focus();
  });

  const label = $derived(scriptText(prompt.label, prompt.key, prompt.params));
  const options = $derived(
    (prompt.choices ?? []).map((choice) => ({
      value: choice.value,
      label: scriptText(choice.label, choice.key, choice.params),
    })),
  );

  function submit(): void {
    if (prompt.kind === 'confirm') {
      onreply({ id: prompt.id, value: true });
      return;
    }
    if (prompt.kind === 'choice' && value === undefined) {
      missingChoice = true;
      return;
    }
    onreply({ id: prompt.id, value: String(value ?? '') });
    if (prompt.kind === 'secret') value = '';
  }

  function cancel(): void {
    onreply({ id: prompt.id, cancel: true });
  }
</script>

<FormSheet
  open
  {title}
  closeLabel={t('actions.cancel')}
  message={prompt.kind === 'confirm' ? label : undefined}
  submitLabel={prompt.kind === 'confirm' ? ti('prompt.yes') : ti('prompt.submit')}
  error={missingChoice ? ti('prompt.choose') : error}
  onsubmit={submit}
  onclose={cancel}
>
  {#if prompt.kind === 'text'}
    <TextField {label} bind:value autocomplete="off" />
  {:else if prompt.kind === 'secret'}
    <TextField
      {label}
      type="password"
      bind:value
      autocomplete="off"
      showPasswordLabel={t('actions.show_password')}
      hidePasswordLabel={t('actions.hide_password')}
    />
  {:else if prompt.kind === 'choice'}
    <RadioGroup {label} {options} bind:value />
  {/if}
  {#snippet actions()}
    {#if prompt.kind === 'confirm'}
      <Button
        variant="outlined"
        bind:element={noButton}
        onclick={() => onreply({ id: prompt.id, value: false })}
      >
        {ti('prompt.no')}
      </Button>
    {/if}
  {/snippet}
</FormSheet>
