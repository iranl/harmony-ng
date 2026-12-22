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
 * What a save writes into the remotes' maps, taken when it starts: the user may open another
 * activity before the Hub answers, and the editor's state is then that activity's.
 */
export class ButtonsWrite {
  /** The remotes the write could not reach, and why. */
  failures: SlotFailure[] = [];

  constructor(
    private readonly http: MapHttp,
    /** Null writes nothing. */
    private readonly choice: RoleChoice | null,
    /** The draft's devices. */
    private readonly devices: readonly Device[],
    /** Every device of the Hub, to tell what a key sends now. */
    private readonly knows: readonly Device[],
    /** The paired remotes: a role can be picked only once they are known. */
    private readonly slots: readonly RfSlot[],
    /** Called once the activity is saved and its keys written or told. */
    private readonly written: () => void,
  ) {}

  /**
   * Writes the roles into each paired remote's map, read again first. The activity is saved by
   * then, so a failure stops nothing else: it is told by {@link message}. A map of the older
   * layout is read with its activities moved into `activities` (getButtonMap()).
   */
  async apply(activityId: string): Promise<void> {
    if (this.choice === null) return;
    try {
      await this.write(activityId, this.choice);
    } finally {
      this.written();
    }
  }

  private async write(activityId: string, choice: RoleChoice): Promise<void> {
    for (const slot of this.slots) {
      try {
        const map = await getButtonMap(this.http, slot.slot);
        const next = withRoles(map, activityId, choice, this.devices, this.knows);
        if (next !== map) await saveButtonMap(this.http, slot.slot, next);
      } catch (error) {
        this.failures.push({ slot, reason: errorMessage(error) });
      }
    }
  }

  /** "Watch TV saved", or which remotes did not take its keys, and why. */
  message(name: string): string {
    if (this.failures.length === 0) return t('activity_editor.saved', { name });
    const each = this.failures.map(({ slot, reason }) =>
      t('activity_editor.slot_reason', { slot: slotLabel(slot), reason }),
    );
    return t('activity_editor.saved_without_buttons', { name, reasons: each.join('; ') });
  }
}

/**
 * The editor's Buttons step (docs/UI_DESIGN.md 7.4): the control roles chosen for the activity,
 * written into the button map of every paired Harmony remote once the Hub has stored the
 * activity (a new one has no id before). The maps are read to show what the keys do now, and read
 * again at the write, so a change another client made meanwhile stays.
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

  /** The paired remotes the roles go to; null until known. */
  slots = $state.raw<readonly RfSlot[] | null>(null);
  private proposedFor: string | null = null;
  /** The last proposal: a role that differs from it was picked by hand. */
  private proposal: RoleChoice | null = null;
  private reads = 0;
  /** Counts the activities opened ({@link reset}). */
  private opened = 0;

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
   * Proposes the roles once per set of devices, for an activity the Hub does not have yet and
   * once a remote is known to be paired: an existing one keeps its keys until a role is picked. A
   * role changed by hand, to "Not set" or to a device the activity still has, stays.
   */
  proposeOnce(draft: ActivityDraft, all: readonly Device[]): void {
    if (draft.id !== undefined || !this.slots?.length) return;
    const devices = draftDevices(draft, all);
    const key = devices.map((device) => device.id).join('\n');
    if (key === this.proposedFor) return;
    this.proposedFor = key;
    const proposal = proposeRoles(devices);
    if (!CONTROL_ROLES.some((role) => proposal[role] !== '')) return;
    const has = (id: string) => devices.some((device) => String(device.id) === id);
    // Changed since the last proposal, to "Not set" too; a device the activity left is proposed anew.
    const byHand = (role: ControlRole) =>
      this.proposal !== null &&
      this.choice[role] !== this.proposal[role] &&
      (this.choice[role] === '' || has(this.choice[role]));
    // Undo goes back to the choice from before the first proposal, not the one before.
    this.beforeProposal ??= $state.snapshot(this.choice);
    this.choice = Object.fromEntries(
      CONTROL_ROLES.map((role) => [role, byHand(role) ? this.choice[role] : proposal[role]]),
    ) as RoleChoice;
    this.proposal = proposal;
  }

  undo(): void {
    this.choice = this.beforeProposal ?? keepRoles();
    this.beforeProposal = null;
  }

  /** Another activity: nothing chosen, nothing read. */
  reset(): void {
    this.reads += 1;
    this.opened += 1;
    this.choice = keepRoles();
    this.beforeProposal = this.maps = this.proposedFor = this.status = this.statusError = null;
    this.proposal = this.slots = null;
  }

  /**
   * What a save writes, taken now. Once written, or told in the snackbar, nothing is left to save:
   * the choice starts over, unless another activity was opened meanwhile (it is that one's then).
   */
  plan(draft: ActivityDraft, all: readonly Device[]): ButtonsWrite {
    const choice = this.changed ? ($state.snapshot(this.choice) as RoleChoice) : null;
    const opened = this.opened;
    return new ButtonsWrite(
      this.http,
      choice,
      draftDevices(draft, all),
      all,
      this.slots ?? [],
      () => {
        if (opened !== this.opened) return;
        this.choice = keepRoles();
        this.beforeProposal = null;
      },
    );
  }

  /** "Volume: AV Receiver · Playback: Streaming Box", for Review, from the draft's devices. */
  summary(devices: readonly Device[]): string {
    if (this.slots?.length === 0) return t('activity_editor.control_no_remotes');
    const parts = CONTROL_ROLES.flatMap((role) => {
      const device = devices.find((each) => String(each.id) === this.choice[role]);
      return device ? [`${t(ROLE_LABELS[role])}: ${device.name}`] : [];
    });
    return parts.join(' · ') || t('activity_editor.control_unchanged');
  }
}
