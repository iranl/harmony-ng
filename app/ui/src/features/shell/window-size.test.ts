import { describe, expect, it } from 'vitest';
import { createWindowSize, type MediaQuery, type MediaQuerySource } from './window-size.svelte';

class FakeMediaQuery implements MediaQuery {
  private readonly listeners = new Set<() => void>();

  constructor(
    readonly query: string,
    public matches: boolean,
  ) {}

  addEventListener(_type: 'change', listener: () => void): void {
    this.listeners.add(listener);
  }

  removeEventListener(_type: 'change', listener: () => void): void {
    this.listeners.delete(listener);
  }

  update(width: number): void {
    const matches = width >= minWidth(this.query);
    if (matches === this.matches) {
      return;
    }
    this.matches = matches;
    for (const listener of this.listeners) {
      listener();
    }
  }
}

class FakeViewport implements MediaQuerySource {
  private readonly queries: FakeMediaQuery[] = [];

  constructor(private width = 360) {}

  matchMedia(query: string): FakeMediaQuery {
    const media = new FakeMediaQuery(query, this.width >= minWidth(query));
    this.queries.push(media);
    return media;
  }

  resize(width: number): void {
    this.width = width;
    for (const media of this.queries) {
      media.update(width);
    }
  }
}

function minWidth(query: string): number {
  return Number(/\d+/.exec(query)?.[0] ?? 0);
}

describe('createWindowSize', () => {
  it('starts from the current viewport width', () => {
    const cases = [
      [360, 'compact'],
      [700, 'medium'],
      [1024, 'expanded'],
    ] as const;

    for (const [width, expected] of cases) {
      const size = createWindowSize(new FakeViewport(width));
      expect(size.current).toBe(expected);
      size.destroy();
    }
  });

  it('moves between the breakpoints', () => {
    const viewport = new FakeViewport();
    const size = createWindowSize(viewport);
    expect(size.current).toBe('compact');

    viewport.resize(600);
    expect(size.current).toBe('medium');

    viewport.resize(900);
    expect(size.current).toBe('expanded');

    viewport.resize(839);
    expect(size.current).toBe('medium');

    viewport.resize(400);
    expect(size.current).toBe('compact');

    size.destroy();
  });

  it('stops following the viewport once destroyed', () => {
    const viewport = new FakeViewport();
    const size = createWindowSize(viewport);

    size.destroy();
    viewport.resize(1024);

    expect(size.current).toBe('compact');
  });
});

describe('window size in landscape', () => {
  function viewport(width: number, height: number): MediaQuerySource {
    return {
      matchMedia(query: string): MediaQuery {
        const minW = Number(/min-width:\s*(\d+)/.exec(query)?.[1] ?? 0);
        const minH = Number(/min-height:\s*(\d+)/.exec(query)?.[1] ?? 0);
        return {
          matches: width >= minW && height >= minH,
          addEventListener: () => {},
          removeEventListener: () => {},
        };
      },
    };
  }

  it('keeps a phone in landscape on the compact layout', () => {
    const size = createWindowSize(viewport(844, 390));
    expect(size.current).toBe('compact');
    size.destroy();
  });

  it('gives a tablet in landscape the expanded layout', () => {
    const size = createWindowSize(viewport(1024, 768));
    expect(size.current).toBe('expanded');
    size.destroy();
  });
});
