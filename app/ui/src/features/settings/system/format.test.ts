import { describe, expect, it } from 'vitest';
import { formatMegabytes, formatUptime, uptimeSeconds } from './format';

describe('system formats', () => {
  it('gives sizes in MB with one decimal', () => {
    expect(formatMegabytes(4608)).toBe('4.5 MB');
    expect(formatMegabytes(0)).toBe('0.0 MB');
  });

  it('gives an uptime in its two largest units', () => {
    expect(formatUptime(2 * 86_400 + 3 * 3_600 + 59)).toBe('2 d 3 h');
    expect(formatUptime(3 * 3_600 + 12 * 60)).toBe('3 h 12 min');
    expect(formatUptime(59)).toBe('0 min');
  });

  it('reads the seconds of the Hub’s uptime text', () => {
    expect(uptimeSeconds('1d 4h 12m (101520s)')).toBe(101_520);
    expect(uptimeSeconds('1d 4h 12m')).toBeNull();
  });
});
