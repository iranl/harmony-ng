<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { NAV_KEY_CHOICES, NAV_ROLES, type NavKeys, type NavRole } from './nav-keys';
  import { keyName } from './remote-drawings';

  /**
   * The physical navigation keys of one context of a touch remote (an activity, or Off): which key
   * moves up, down, left (the previous page), right (the next page), selects and goes back. A key
   * set here drives the screen in that context and is not sent to the Hub. With the touchscreen off
   * each of the six needs a key; the button fills the empty ones with the default keys.
   */
  interface Props {
    keys: NavKeys;
    /** The touchscreen is off: every role needs a key. */
    required: boolean;
    /** Off (no activity running) rather than an activity. */
    off: boolean;
    onchange: (role: NavRole, key: string | null) => void;
    ondefaults: () => void;
  }

  let { keys, required, off, onchange, ondefaults }: Props = $props();

  const ROLE_LABELS: Record<NavRole, MessageKey> = {
    up: 'remote_map.nav_role_up',
    down: 'remote_map.nav_role_down',
    left: 'remote_map.nav_role_left',
    right: 'remote_map.nav_role_right',
    select: 'remote_map.nav_role_select',
    back: 'remote_map.nav_role_back',
  };

  const options = $derived([
    { value: '', label: t('remote_map.nav_key_none') },
    ...NAV_KEY_CHOICES.map((id) => ({ value: id, label: keyName(id, 'touch') })),
  ]);
  const missing = $derived(NAV_ROLES.some((role) => !keys[role]));
</script>

<section class="nav-keys">
  <SectionLabel label={t('remote_map.nav_keys')} />
  <p class="note">{t(off ? 'remote_map.nav_keys_hint_off' : 'remote_map.nav_keys_hint')}</p>
  <div class="roles">
    {#each NAV_ROLES as role (role)}
      <SelectField
        label={t(ROLE_LABELS[role])}
        {options}
        value={keys[role] ?? ''}
        error={required && !keys[role] ? t('remote_map.nav_key_needed') : undefined}
        onchange={(value) => onchange(role, value || null)}
      />
    {/each}
  </div>
  {#if missing}
    <div>
      <Button size="small" variant="outlined" onclick={ondefaults}>
        {t('remote_map.nav_keys_defaults')}
      </Button>
    </div>
  {/if}
</section>

<style>
  .nav-keys {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .roles {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(150px, 1fr));
    gap: var(--space-3);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-caption);
  }
</style>
