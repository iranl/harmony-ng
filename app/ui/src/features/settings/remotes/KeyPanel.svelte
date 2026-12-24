<script lang="ts" module>
  import type { MessageKey } from '../../../lib/i18n/index.svelte';
  import type { BindingSource } from './binding-source';

  /** The provenance badge of a key (docs/UI_INVENTORY.md section 21). */
  export const SOURCE_LABELS: Record<BindingSource, MessageKey> = {
    here: 'remote_map.source_here',
    default: 'remote_map.source_default',
    name: 'remote_map.source_name',
    fixed: 'remote_map.source_fixed',
    none: 'remote_map.source_none',
  };
</script>

<script lang="ts">
  import Badge from '../../../lib/components/Badge.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { summarizeBinding, type MappingScope, type Names } from './button-map';
  import { isBound, type ResolvedBinding } from './binding-source';
  import { keyName, type RemoteModel } from './remote-drawings';

  /** The selected key: what it does in the page's context, where that comes from, and Edit. */
  interface Props {
    keyId: string;
    /** The remote of the page's slot: it decides what the home control keys are called. */
    model: RemoteModel;
    resolved: ResolvedBinding;
    scope: MappingScope;
    reserved: boolean;
    /** The page can edit the key: not a reserved one, nor Off on a touch remote. */
    editable: boolean;
    /** What the key's press does whatever the map gives it (Off ending the activity); else null. */
    tap: string | null;
    names: Names;
    /** The activity whose bindings a home control key on a device's page is shown with. */
    activity: string;
    onedit: () => void;
  }

  let { keyId, model, resolved, scope, reserved, editable, tap, names, activity, onedit }: Props =
    $props();

  const titleId = $props.id();

  const HINTS: Partial<Record<BindingSource, MessageKey>> = {
    default: 'remote_map.hint_default',
    name: 'remote_map.hint_name',
    fixed: 'remote_map.hint_fixed',
  };
  const now = $derived.by((): string => {
    if (tap) return summarizeBinding(resolved.binding, names, tap);
    // Its own "nothing" in an activity: the fallback entry's binding is not used.
    const { binding } = resolved;
    const holds = Boolean(binding?.longPress || binding?.doublePress);
    if (resolved.source === 'here' && !isBound(binding) && !holds && scope === 'activity') {
      return t('remote_map.nothing_here');
    }
    return summarizeBinding(resolved.binding, names);
  });
  const hint = $derived.by((): string | null => {
    if (reserved) return t('remote_map.hint_reserved');
    if (resolved.source === 'none' && scope === 'layer') return t('remote_map.hint_layer');
    if (tap && editable) return t('remote_map.hint_fixed_presses');
    if (resolved.source === 'default' && scope === 'device') {
      return t('remote_map.hint_device', { activity });
    }
    const key = HINTS[resolved.source];
    return key ? t(key) : null;
  });
</script>

<section class="panel" aria-labelledby={titleId}>
  <div class="head">
    <h3 id={titleId}>{keyName(keyId, model)}</h3>
    <Badge label={t(reserved ? 'remote_map.source_reserved' : SOURCE_LABELS[resolved.source])} />
  </div>
  <p class="now">{now}</p>
  {#if hint}
    <p class="hint">{hint}</p>
  {/if}
  {#if editable}
    <div class="actions">
      <Button size="small" onclick={onedit}>{t('remotes.edit_key')}</Button>
    </div>
  {/if}
</section>

<style>
  .panel {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-4);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .head {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }

  h3 {
    margin: 0;
    font-size: var(--size-card-title);
  }

  p {
    margin: 0;
  }

  .hint {
    color: var(--text-variant);
    font-size: var(--size-caption);
  }

  .actions {
    display: flex;
    justify-content: flex-end;
  }
</style>
