/**
 * Phosphor icons (@phosphor-icons/core, pinned to the version of the remote themes). Each icon is
 * an SVG of one or more paths on a 256-unit grid, filled with the current colour; the app keeps
 * only the paths and draws them with Icon.svelte, so no icon markup is injected as HTML.
 */
export const PHOSPHOR_VIEWBOX = '0 0 256 256';

/** An icon in its two weights: regular in rows, bars and buttons, fill for the selected tab. */
export interface IconWeights {
  readonly regular: readonly string[];
  readonly fill: readonly string[];
}

/** The `d` attribute of every path of a Phosphor SVG, in order. */
export function phosphorPaths(svg: string): readonly string[] {
  return Array.from(svg.matchAll(/<path d="([^"]+)"/g), (match) => match[1]);
}
