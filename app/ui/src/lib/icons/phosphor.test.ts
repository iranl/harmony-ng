import fill from '@phosphor-icons/core/assets/fill/stack-fill.svg?raw';
import regular from '@phosphor-icons/core/assets/regular/television.svg?raw';
import { describe, expect, it } from 'vitest';
import { phosphorPaths } from './phosphor';

describe('phosphorPaths', () => {
  it('keeps the one path of an icon', () => {
    const paths = phosphorPaths(regular);

    expect(paths).toHaveLength(1);
    expect(paths[0]).toMatch(/^M216,64H147\.31/);
  });

  it('keeps every path of an icon drawn in several', () => {
    expect(phosphorPaths(fill)).toHaveLength(3);
  });
});
