<script lang="ts">
  import CodeBlock from '../../../lib/components/CodeBlock.svelte';
  import Disclosure from '../../../lib/components/Disclosure.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { MQTT_TOPICS, sendCommandScript } from './home-assistant';

  /**
   * What an automation needs from the broker (docs/UI_INVENTORY.md 12.02, 12.03): the topics under
   * the stored base topic, and the `scripts.yaml` script the action builder calls.
   */
  let { baseTopic }: { baseTopic: string } = $props();
</script>

<Disclosure title={t('ha.topics')}>
  <p class="hint">{t('ha.topics_hint')}</p>
  <dl>
    {#each MQTT_TOPICS as entry (entry.topic)}
      <dt><code>{baseTopic}/{entry.topic}</code></dt>
      <dd>
        {t(entry.key)}{#if entry.retained}<span class="retained">{t('ha.retained')}</span>{/if}
      </dd>
    {/each}
  </dl>
</Disclosure>

<Disclosure title={t('ha.script')}>
  <p class="hint">{t('ha.script_hint')}</p>
  <CodeBlock
    label={t('ha.script')}
    text={sendCommandScript(baseTopic)}
    wrap={false}
    copy={{ label: t('ha.copy'), done: t('ha.copied'), failed: t('ha.copy_failed') }}
  />
</Disclosure>

<style>
  .hint {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.4;
  }

  dl {
    margin: var(--space-3) 0 0;
  }

  dt {
    margin-top: var(--space-3);
    overflow-wrap: anywhere;
  }

  code {
    font-family: var(--font-mono);
    font-size: var(--size-label);
  }

  dd {
    margin: var(--space-1) 0 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.4;
  }

  .retained {
    margin-left: var(--space-2);
    color: var(--text);
    font-size: var(--size-caption);
  }
</style>
