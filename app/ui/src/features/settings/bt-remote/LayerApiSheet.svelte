<script lang="ts">
  import CodeBlock from '../../../lib/components/CodeBlock.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { curlCommand, restCommandYaml, type LayerCall } from './layer-api';

  /**
   * How an app, a script or Home Assistant turns a shared key layer on and off, with the calls to
   * copy: a `curl` command for each and Home Assistant's `rest_command`s.
   */
  interface Props {
    open: boolean;
    call: LayerCall;
    onclose: () => void;
  }

  let { open, call, onclose }: Props = $props();

  const copy = $derived({ label: t('ha.copy'), done: t('ha.copied'), failed: t('ha.copy_failed') });
</script>

<Sheet {open} title={t('b25.api_title')} closeLabel={t('actions.close')} {onclose}>
  <div class="body">
    <p class="note">{t('b25.api_intro')}</p>
    {#if !call.name}
      <p class="note">{t('b25.api_activity')}</p>
    {/if}
    {#if call.token}
      <p class="note">
        {t('b25.api_token')}
        <a href="#/settings/users" onclick={onclose}>{t('tokens.create')}</a>
      </p>
    {/if}
    <section>
      <h3>{t('b25.api_on')}</h3>
      <CodeBlock label={t('b25.api_on')} text={curlCommand(call, true)} {copy} />
    </section>
    <section>
      <h3>{t('b25.api_off')}</h3>
      <CodeBlock label={t('b25.api_off')} text={curlCommand(call, false)} {copy} />
    </section>
    <section>
      <h3>{t('b25.api_ha')}</h3>
      <CodeBlock label={t('b25.api_ha')} text={restCommandYaml(call)} {copy} />
    </section>
  </div>
</Sheet>

<style>
  .body {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
  }

  h3 {
    margin: 0;
    font-size: var(--size-body);
    font-weight: 600;
  }
</style>
