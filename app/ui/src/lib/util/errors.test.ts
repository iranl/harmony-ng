import { describe, expect, it } from 'vitest';
import { errorMessage } from './errors';

describe('errorMessage', () => {
  it('gives the message of an Error and the text of anything else thrown', () => {
    expect(errorMessage(new Error('send queue full'))).toBe('send queue full');
    expect(errorMessage('offline')).toBe('offline');
  });
});
