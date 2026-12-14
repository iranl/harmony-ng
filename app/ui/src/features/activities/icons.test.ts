import { describe, expect, it } from 'vitest';
import { activityIconName, ICON_CHOICES, iconChoice } from './icons';

describe('activity icon choices', () => {
  it('offers the 28 icons of the legacy editor', () => {
    expect(ICON_CHOICES).toHaveLength(28);
    expect(ICON_CHOICES.at(-1)).toBe('generic.png');
    expect(iconChoice('MUSIC')).toBe('music.png');
    expect(iconChoice('apple_tv.png')).toBeUndefined();
  });

  it('names a choice, a brand as it is, and keeps any other value', () => {
    expect(activityIconName('music.png')).toBe('Music');
    expect(activityIconName('apple')).toBe('Apple TV');
    expect(activityIconName('generic.png')).toBe('Other');
    expect(activityIconName('sunset.jpg')).toBe('sunset.jpg');
  });
});
