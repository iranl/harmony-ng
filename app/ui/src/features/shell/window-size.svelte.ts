/** Responsive window classes of docs/UI_DESIGN.md section 6.1. */
export type WindowSizeClass = 'compact' | 'medium' | 'expanded';

export interface MediaQuery {
  readonly matches: boolean;
  addEventListener(type: 'change', listener: () => void): void;
  removeEventListener(type: 'change', listener: () => void): void;
}

/** The part of `window` the tracker needs, so a test can supply a fake viewport. */
export interface MediaQuerySource {
  matchMedia(query: string): MediaQuery;
}

export interface WindowSize {
  readonly current: WindowSizeClass;
  destroy(): void;
}

// A phone in landscape (844 x 390, say) is wide but short: section 6.1 keeps it on the compact
// layout, so the wider classes also need a height a phone in landscape does not have.
const MIN_HEIGHT = '(min-height: 480px)';
const MEDIUM_QUERY = `(min-width: 600px) and ${MIN_HEIGHT}`;
export const EXPANDED_QUERY = `(min-width: 840px) and ${MIN_HEIGHT}`;

export function createWindowSize(source: MediaQuerySource = window): WindowSize {
  const medium = source.matchMedia(MEDIUM_QUERY);
  const expanded = source.matchMedia(EXPANDED_QUERY);

  const read = (): WindowSizeClass => {
    if (expanded.matches) return 'expanded';
    return medium.matches ? 'medium' : 'compact';
  };

  let current = $state<WindowSizeClass>(read());

  const update = (): void => {
    current = read();
  };

  medium.addEventListener('change', update);
  expanded.addEventListener('change', update);

  return {
    get current() {
      return current;
    },
    destroy(): void {
      medium.removeEventListener('change', update);
      expanded.removeEventListener('change', update);
    },
  };
}
