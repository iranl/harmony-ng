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

const MEDIUM_QUERY = '(min-width: 600px)';
const EXPANDED_QUERY = '(min-width: 840px)';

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
