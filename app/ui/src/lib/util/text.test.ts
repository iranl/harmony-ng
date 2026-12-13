import { describe, expect, it } from 'vitest';
import { byteLength } from './text';

describe('byteLength', () => {
  it('counts the UTF-8 bytes of a text, not its characters', () => {
    expect(byteLength('hub')).toBe(3);
    expect(byteLength('Café')).toBe(5);
    expect(byteLength('📺')).toBe(4);
  });
});
