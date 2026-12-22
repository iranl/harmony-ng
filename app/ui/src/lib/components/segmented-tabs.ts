/**
 * Id of the tab button for a segment.
 *
 * Pair it with the `id` prop of `SegmentedTabs` so a panel can point back at its tab:
 *
 * ```svelte
 * <SegmentedTabs id="activity" ... />
 * <div role="tabpanel" aria-labelledby={segmentTabId('activity', 'running')}>…</div>
 * ```
 */
export function segmentTabId(uid: string, segmentId: string): string {
  // An id cannot hold whitespace (aria-labelledby splits on it); percent-encode the segment id.
  return `${uid}-tab-${encodeURIComponent(segmentId)}`;
}
