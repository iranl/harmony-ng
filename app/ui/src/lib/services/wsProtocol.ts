import {
  CONFIG_FILE_NAMES,
  HUB_EVENT_NAMES,
  type ActivityCurrentState,
  type ActivityStateEvent,
  type ActivityStateName,
  type ConfigFileName,
  type DeviceStateEntry,
  type DeviceStateEvent,
  type DeviceStateRemoved,
  type HubEventName,
  type HubSnapshot,
} from './types';

/** Why a snapshot no longer lines up with the last sequence this client processed. */
export type ResyncReason = 'missed' | 'restart';

export interface ResyncInfo {
  /** `missed`: events were pushed while disconnected; `restart`: the daemon sequence reset. */
  reason: ResyncReason;
  /** Last sequence number processed before the snapshot. */
  lastSeq: number;
  /** Sequence carried by the snapshot. */
  snapshotSeq: number;
  /** Config files whose tracked mtime differs from the previous snapshot. */
  changedFiles: ConfigFileName[];
}

export interface SequenceGap {
  /** Last sequence number processed. */
  lastSeq: number;
  /** Sequence number of the event that just arrived. */
  received: number;
  /** How many events were not seen. */
  missed: number;
}

export function activityStateName(code: number): ActivityStateName {
  switch (code) {
    case 2:
      return 'running';
    case 3:
      return 'stopping';
    case 1:
      return 'starting';
    default:
      return 'idle';
  }
}

/** The `GET /api/activity` reply as an event a listener can consume like a pushed one. */
export function activityStateFromRest(state: ActivityCurrentState): ActivityStateEvent {
  return {
    type: 'activity_state',
    activity: String(state.activity ?? '-1'),
    state: state.state,
    stateName: state.stateName ?? activityStateName(state.state),
    busy: Boolean(state.busy),
    sending: Boolean(state.sending),
    queued: state.queued ?? null,
    ...(state.running ? { running: state.running } : {}),
  };
}

export function isHubEventName(value: string): value is HubEventName {
  return (HUB_EVENT_NAMES as readonly string[]).includes(value);
}

/** Device states by device id, as the snapshot lists them (docs/API.md 10.14). */
export type DeviceStates = Readonly<Record<string, DeviceStateEntry>>;

export function deviceStatesFromSnapshot(snapshot: HubSnapshot): DeviceStates {
  return Object.fromEntries((snapshot.device_state ?? []).map((entry) => [entry.device, entry]));
}

/** An entry that drops its device's state (docs/API.md 10.13f): the flag set, not just present. */
function isRemoved(entry: DeviceStateEvent['devices'][number]): entry is DeviceStateRemoved {
  return 'removed' in entry && entry.removed === true;
}

/** The states after a `device_state` event: its entries replace theirs, `removed` drops one. */
export function applyDeviceStates(states: DeviceStates, event: DeviceStateEvent): DeviceStates {
  const next = { ...states };
  for (const entry of event.devices) {
    if (isRemoved(entry)) delete next[entry.device];
    else next[entry.device] = entry;
  }
  return next;
}

/** Config files whose tracked mtime differs between two snapshots (docs/API.md 10.14). */
export function changedConfigFiles(previous: HubSnapshot, next: HubSnapshot): ConfigFileName[] {
  const before = previous.config?.files ?? {};
  const after = next.config?.files ?? {};
  return CONFIG_FILE_NAMES.filter((name) => before[name] !== after[name]);
}

/**
 * The resync a later snapshot implies (docs/API.md 10.14): missed events when its sequence moved
 * forward, a daemon restart when it went back. Null when the sequence still follows the last one.
 */
export function resyncFor(
  previous: HubSnapshot,
  lastSeq: number,
  next: HubSnapshot,
): ResyncInfo | null {
  const snapshotSeq = typeof next.seq === 'number' ? next.seq : null;
  if (snapshotSeq === null || snapshotSeq === lastSeq) return null;

  return {
    reason: snapshotSeq > lastSeq ? 'missed' : 'restart',
    lastSeq,
    snapshotSeq,
    changedFiles: changedConfigFiles(previous, next),
  };
}

/** The gap a newly received sequence leaves, or null for a contiguous frame. */
export function sequenceGap(lastSeq: number, received: number): SequenceGap | null {
  if (received <= lastSeq + 1) return null;
  return { lastSeq, received, missed: received - lastSeq - 1 };
}
