import { describe, expect, it } from 'vitest';
import {
  estimateDataUrlBytes,
  normalizeHexColor,
  sanitizeIconName,
  svgTextToDataUrl,
} from './customIconProcessor';

describe('customIconProcessor', () => {
  it('normalizes 3- and 6-digit hex colors', () => {
    expect(normalizeHexColor('abc')).toBe('#aabbcc');
    expect(normalizeHexColor('#E50914')).toBe('#e50914');
    expect(normalizeHexColor('not-a-color')).toBeNull();
    expect(normalizeHexColor(undefined)).toBeNull();
  });

  it('sanitizes icon names for Hub and RF push limits', () => {
    expect(sanitizeIconName('custom_Netflix HD!.png')).toBe('netflix_hd');
    expect(sanitizeIconName('BBC One (UK).svg', 19)).toBe('bbc_one_uk');
    expect(sanitizeIconName('very_long_channel_logo_name_here.png', 19)).toBe(
      'very_long_channel_l',
    );
    expect(sanitizeIconName('!!!')).toBe('icon');
  });

  it('estimates base64 data URL byte sizes accurately', () => {
    // "PNG" -> 3 bytes -> "UE5H"
    expect(estimateDataUrlBytes('data:image/png;base64,UE5H')).toBe(3);
    // "PN" -> 2 bytes -> "UE4="
    expect(estimateDataUrlBytes('data:image/png;base64,UE4=')).toBe(2);
    // "P" -> 1 byte -> "UA=="
    expect(estimateDataUrlBytes('data:image/png;base64,UA==')).toBe(1);
    expect(estimateDataUrlBytes('invalid')).toBe(0);
  });

  it('converts SVG text to a tinted data URL without HTML injection', () => {
    const svg = '<svg viewBox="0 0 24 24"><path d="M0 0h24v24H0z"/></svg>';
    const url = svgTextToDataUrl(svg, 'E50914');
    expect(url.startsWith('data:image/svg+xml;base64,')).toBe(true);
    const decoded = atob(url.split(',')[1]);
    expect(decoded).toContain('fill="#e50914"');
  });
});
