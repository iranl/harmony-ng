import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import { getButtonMap, saveButtonMap } from '../../../lib/services/button-maps';
import type { HubHttpClient } from '../../../lib/services/http';
import { getRfStatus } from '../../../lib/services/rf';
import type { Device, RemoteSlotMap, RfSlot, RfStatus } from '../../../lib/services/types';
import { errorMessage } from '../../../lib/util/errors';
import { slotLabel } from '../../settings/remotes/slot-summary';
import { draftDevices, type ActivityDraft } from '../draft';
import {
  CONTROL_ROLES,
  keepRoles,
  proposeRoles,
  withRoles,
  type ControlRole,
  type RoleChoice,
} from './control-roles';

type MapHttp = Pick<HubHttpClient, 'get' | 'post'>;

export const ROLE_LABELS: Readonly<Record<ControlRole, MessageKey>> = {
  volume: 'activity_editor.control_volume',
  navigation: 'activity_editor.control_navigation',
  playback: 'activity_editor.control_playback',
  channels: 'activity_editor.control_channels',
  numbers: 'activity_editor.control_numbers',
};

/** A paired remote and its button map as read, or why it could not be read. */
export interface SlotMap {
  slot: RfSlot;
  map: RemoteSlotMap | null;
  error: string | null;
}

export interface SlotFailure {
  slot: RfSlot;
  reason: string;
}

/**
 * The editor's Buttons step (docs/UI_DESIGN.md 7.4): the control roles chosen for the activity,
 * written into the button map of every paired remote once the Hub has stored the activity (a new
 * one has no id before). The maps are read to show what the keys do now, and read again at the
 * write, so a change another client made meanwhile stays.
 */
export class ActivityButtons {
  choice = $state<RoleChoice>(keepRoles());
  /** The choice from before the first proposal, for Undo; null when none was made. */
  beforeProposal = $state<RoleChoice | null>(null);
  /** The paired remotes' maps; null until read. */
  maps = $state<SlotMap[] | null>(null);
  /** The RF status read here when the Hub's event stream has not given one. */
  status = $state<RfStatus | null>(null);
  statusError = $state<string | null>(null);
  /** Whether a save would write anything. */
  changed = $derived(CONTROL_ROLES.some((role) => this.choice[role] !== ''));

  /** The paired remotes the roles go to. */
  private slots: readonly RfSlot[] = [];
  /** The remotes the last {@link apply} could not write. */
  private unset: SlotFailure[] = [];
  private proposedFor: string | null = null;
  private reads = 0;

  constructor(private readonly http: MapHttp) {}

  /** Reads the maps of the paired remotes; a read started since, or a reset, drops this one. */
  async load(slots: readonly RfSlot[]): Promise<void> {
    const read = ++this.reads;
    this.slots = slots;
    const maps = await Promise.all(
      slots.map(async (slot): Promise<SlotMap> => {
        try {
          return { slot, map: await getButtonMap(this.http, slot.slot), error: null };
        } catch (error) {
          return { slot, map: null, error: errorMessage(error) };
        }
      }),
    );
    if (read === this.reads) this.maps = maps;
  }

  /** Reads which remotes are paired, for a Hub whose events have not said it yet. */
  async readStatus(): Promise<void> {
    const read = this.reads;
    try {
      const status = await getRfStatus(this.http);
      if (read === this.reads) this.status = status;
    } catch (error) {
      if (read === this.reads) this.statusError = errorMessage(error);
    }
  }

  /**
   * Proposes the roles once per set of devices, for an activity the Hub does not have yet: an
   * existing one keeps its keys until a role is picked.
   */
  proposeOnce(draft: ActivityDraft, all: readonly Device[]): void {
    if (draft.id !== undefined) return;
    const devices = draftDevices(draft, all);
    const key = devices.map((device) => device.id).join('\n');
    if (key === this.proposedFor) return;
    this.proposedFor = key;
    const proposal = proposeRoles(devices);
    if (!CONTROL_ROLES.some((role) => proposal[role] !== '')) return;
    // Undo goes back to the choice from before the first proposal, not the one before.
    this.beforeProposal ??= $state.snapshot(this.choice);
    this.choice = proposal;
  }

  undo(): void {
    this.choice = this.beforeProposal ?? keepRoles();
    this.beforeProposal = null;
  }

  /** Another activity: nothing chosen, nothing read. */
  reset(): void {
    this.reads += 1;
    this.choice = keepRoles();
    this.beforeProposal = this.maps = this.proposedFor = this.status = this.statusError = null;
    this.slots = [];
  }

  /**
   * Writes the chosen roles into each paired remote's map, read again first, with the devices
   * the draft still has, then starts over from no choice. The remotes whose map was not written
   * are kept for {@link savedMessage}: the activity is saved by then, so a failure stops nothing
   * else.
   */
  async apply(activityId: string, draft: ActivityDraft, all: readonly Device[]): Promise<void> {
    this.unset = [];
    if (!this.changed) return;
    const choice = $state.snapshot(this.choice);
    const devices = draftDevices(draft, all);
    for (const slot of this.slots) {
      try {
        const map = await getButtonMap(this.http, slot.slot);
        const next = withRoles(map, activityId, choice, devices);
        if (JSON.stringify(next) !== JSON.stringify(map)) {
          await saveButtonMap(this.http, slot.slot, next);
        }
      } catch (error) {
        this.unset.push({ slot, reason: errorMessage(error) });
      }
    }
    // Written, or told in the snackbar: nothing is left to save or to discard.
    this.choice = keepRoles();
    this.beforeProposal = null;
  }

  /** "Watch TV saved", or which remotes did not take its keys, and why. */
  savedMessage(name: string): string {
    if (this.unset.length === 0) return t('activity_editor.saved', { name });
    return t('activity_editor.saved_without_buttons', {
      name,
      slots: this.unset.map(({ slot }) => slotLabel(slot)).join(', '),
      reason: this.unset[0]!.reason,
    });
  }

  /** "Volume: AV Receiver · Playback: Streaming Box", for Review. */
  summary(devices: readonly Device[]): string {
    const parts = CONTROL_ROLES.flatMap((role) => {
      const device = devices.find((each) => String(each.id) === this.choice[role]);
      return device ? [`${t(ROLE_LABELS[role])}: ${device.name}`] : [];
    });
    return parts.join(' · ') || t('activity_editor.control_unchanged');
  }
}
