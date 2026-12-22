<script lang="ts">
  import { untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { isRemote, rfSlots } from '../../../lib/services/rf-status';
  import type { Device, RfStatus } from '../../../lib/services/types';
  import { keyName } from '../../settings/remotes/remote-drawings';
  import { slotLabel } from '../../settings/remotes/slot-summary';
  import { draftDevices, type ActivityDraft } from '../draft';
  import { ROLE_LABELS, type ActivityButtons } from './activity-buttons.svelte';
  import {
    CONTROL_ROLES,
    roleCount,
    roleDevices,
    roleKeys,
    type ControlRole,
  } from './control-roles';

  /**
   * The Buttons step (docs/UI_DESIGN.md 7.4): which of the activity's devices takes the volume,
   * the navigation, the playback, the channels and the number keys of every paired Harmony
   * remote. A new activity starts from a proposal, once the remotes are known, with Undo; an
   * existing one keeps its keys until a role is picked, and says what each role's keys do now on
   * each remote, as the Hub finds them.
   */
  interface Props {
    buttons: ActivityButtons;
    draft: ActivityDraft;
    devices: Device[];
    /** Null until the Hub's RF status is known. */
    rfStatus: RfStatus | null;
  }

  let { buttons, draft, devices, rfStatus }: Props = $props();

  /** The paired remotes the roles go to. */
  const status = $derived(rfStatus ?? buttons.status);
  const slots = $derived(status ? rfSlots(status).filter(isRemote) : null);
  const chosen = $derived(draftDevices(draft, devices));
  const isNew = $derived(draft.id === undefined);
  const count = $derived(roleCount(buttons.choice, chosen));
  // An RF status event comes with every battery report: the maps are read again for another set
  // of remotes only.
  const slotKey = $derived(slots?.map((slot) => slot.slot).join(',') ?? null);

  // svelte-ignore state_referenced_locally
  if (rfStatus === null && buttons.status === null) void buttons.readStatus();

  // The proposal waits for the paired remotes: with none, nothing would be written.
  $effect(() => {
    if (slotKey === null) return;
    untrack(() => {
      void buttons.load(slots ?? []);
      buttons.proposeOnce(draft, devices);
    });
  });

  const nameOf = (id: string) => devices.find((device) => String(device.id) === id)?.name ?? id;

  function options(role: ControlRole) {
    return [
      {
        value: '',
        label: t(isNew ? 'activity_editor.control_not_set' : 'activity_editor.control_keep'),
      },
      ...chosen.flatMap((device) => {
        const count = roleKeys(role, device).length;
        return count === 0
          ? []
          : [
              {
                value: String(device.id),
                label: t('activity_editor.control_device', { name: device.name, count }),
              },
            ];
      }),
    ];
  }

  /** The keys the chosen device takes, or what the keys do now on each remote. */
  function hint(role: ControlRole): string | undefined {
    const device = chosen.find((each) => String(each.id) === buttons.choice[role]);
    if (device) {
      const keys = roleKeys(role, device).map(({ key }) => keyName(key));
      return t('activity_editor.control_keys', { keys: keys.join(', ') });
    }
    const id = draft.id;
    if (id === undefined || !buttons.maps) return undefined;
    const now = buttons.maps.flatMap(({ slot, map }) =>
      map ? [{ slot, names: roleDevices(map, id, role, devices).map(nameOf).join(', ') }] : [],
    );
    if (now.length === 0) return undefined;
    if (now.every((each) => each.names === now[0]!.names)) {
      return now[0]!.names
        ? t('activity_editor.control_now', { devices: now[0]!.names })
        : t('activity_editor.control_now_none');
    }
    // The remotes differ: each says its own.
    const each = now.map(({ slot, names }) =>
      t('activity_editor.control_on_slot', {
        devices: names || t('activity_editor.control_none'),
        slot: slotLabel(slot),
      }),
    );
    return t('activity_editor.control_now', { devices: each.join('; ') });
  }
</script>

<div class="buttons-step">
  {#if slots === null && buttons.statusError}
    <Banner
      tone="error"
      message={t('activity_editor.remotes_unreadable', { reason: buttons.statusError })}
    />
  {:else if slots === null}
    <p class="note" role="status">{t('app.loading')}</p>
  {:else if slots.length === 0}
    <p class="note">{t('activity_editor.no_remotes')}</p>
  {:else}
    {#if buttons.beforeProposal !== null}
      <Banner
        message={t('activity_editor.buttons_proposed', count)}
        action={{ label: t('activity_editor.undo'), onclick: () => buttons.undo() }}
      />
    {/if}
    {#each buttons.maps ?? [] as each (each.slot.slot)}
      {#if each.error}
        <Banner
          tone="warning"
          message={t('activity_editor.map_unreadable', {
            slot: slotLabel(each.slot),
            reason: each.error,
          })}
        />
      {/if}
    {/each}
    {#each CONTROL_ROLES as role (role)}
      <SelectField
        label={t(ROLE_LABELS[role])}
        hint={hint(role)}
        bind:value={buttons.choice[role]}
        options={options(role)}
      />
    {/each}
    <p class="note">
      {t('activity_editor.buttons_where', {
        slots: slots.map(slotLabel).join(', '),
      })}
    </p>
  {/if}
</div>

<style>
  .buttons-step {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
  }
</style>
