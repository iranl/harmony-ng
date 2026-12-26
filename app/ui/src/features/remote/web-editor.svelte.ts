import { layoutKey, webLayoutKey, type RemoteLayout } from '../../lib/services/remote-layouts';
import type { StoredLayouts } from '../../lib/services/stored-layouts.svelte';
import { BELOW, samePlace, trimmed, type Place } from './web-edit';
import { webLayout, type LayoutSource, type WebLayout } from './web-layout';

/** The name of an activity's record in the layouts file. */
export const recordKey = (activityId: string): string =>
  webLayoutKey(layoutKey('activity', activityId));

/** One change: the record of its activity and what was selected, on both sides of it. */
interface Change {
  readonly activityId: string;
  /** Undefined for the Hub's own. */
  readonly before: RemoteLayout | undefined;
  readonly after: RemoteLayout | undefined;
  readonly from: Place | null;
  readonly to: Place | null;
  /** Changes in a row that name the same thing are one: a label being typed. */
  readonly merge?: string;
}

/**
 * The unsaved changes of the web remote's editor (docs/BUTTON_EDITING_DESIGN.md 2.5): a draft of
 * each activity's record, and every change since the last save, to undo and redo.
 */
export class WebEditor {
  /** The activity shown. */
  activityId = $state('');
  private selection = $state.raw<Place | null>(null);
  private drafts = $state.raw<Readonly<Record<string, RemoteLayout>>>({});
  private done = $state.raw<readonly Change[]>([]);
  private undone = $state.raw<readonly Change[]>([]);

  constructor(
    private readonly stored: () => Pick<StoredLayouts, 'layouts'>,
    private readonly source: () => LayoutSource,
  ) {}

  /** The records to save, by name. */
  readonly changed = $derived.by(() =>
    Object.fromEntries(Object.entries(this.drafts).map(([id, draft]) => [recordKey(id), draft])),
  );
  readonly dirty = $derived(Object.keys(this.drafts).length > 0);
  readonly canUndo = $derived(this.done.length > 0);
  readonly canRedo = $derived(this.undone.length > 0);

  /** The activity's layout with its changes. */
  readonly layout: WebLayout = $derived.by(() =>
    webLayout(
      { ...this.stored().layouts, ...this.changed },
      layoutKey('activity', this.activityId),
      this.source(),
    ),
  );

  /** What is selected; nothing once its section, or the block over its place, is gone. */
  readonly selected = $derived.by(() => {
    const place = this.selection;
    if (!place || !('section' in place)) return place;
    const { block, sections } = this.layout;
    const there = place.section === BELOW ? !block.hidden : sections[place.section];
    return there ? place : null;
  });

  show(activityId: string): void {
    this.activityId = activityId;
    this.selection = null;
  }

  select(place: Place): void {
    this.selection = place;
  }

  /** Makes a change; `to` is what it leaves selected. */
  change(layout: WebLayout, to: Place | null = this.selected, merge?: string): void {
    this.put({ ...layout }, to, merge);
  }

  /** The app's default, whatever the legacy layout: an empty record. */
  reset(): void {
    this.put({}, null);
  }

  private put(after: RemoteLayout, to: Place | null, merge?: string): void {
    const { activityId, selected: from } = this;
    const change = { activityId, before: this.drafts[activityId], after, from, to, merge };
    const last = this.done.at(-1);
    const merged =
      merge !== undefined &&
      last?.merge === merge &&
      last.activityId === activityId &&
      samePlace(last.to, to);
    this.done = merged ? [...this.done.slice(0, -1), { ...last, after }] : [...this.done, change];
    this.undone = [];
    this.apply(activityId, after, to);
  }

  undo(): void {
    const change = this.done.at(-1);
    if (!change) return;
    this.done = this.done.slice(0, -1);
    this.undone = [...this.undone, change];
    this.apply(change.activityId, change.before, change.from);
  }

  redo(): void {
    const change = this.undone.at(-1);
    if (!change) return;
    this.undone = this.undone.slice(0, -1);
    this.done = [...this.done, change];
    this.apply(change.activityId, change.after, change.to);
  }

  /** Ends the changes: they were saved, or are dropped. */
  clear(): void {
    this.drafts = {};
    this.done = this.undone = [];
    this.selection = null;
  }

  private apply(activityId: string, draft: RemoteLayout | undefined, selected: Place | null): void {
    const drafts: Record<string, RemoteLayout> = { ...this.drafts };
    if (draft) drafts[activityId] = draft;
    else delete drafts[activityId];
    this.drafts = drafts;
    this.activityId = activityId;
    this.selection = selected;
  }
}

/** A record as it goes to the Hub. */
export const toStore = (record: RemoteLayout): RemoteLayout =>
  Array.isArray(record.sections) ? { ...trimmed(record as unknown as WebLayout) } : record;
