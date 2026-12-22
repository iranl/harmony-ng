import { describe, expect, it } from 'vitest';
import { CreatorRequest } from './request.svelte';

describe('CreatorRequest', () => {
  it('says what a request did, or why it failed', async () => {
    const request = new CreatorRequest();
    const run = request.run(async () => 'Sent.');
    expect(request.busy).toBe(true);
    await expect(run).resolves.toBe(true);
    expect(request).toMatchObject({ busy: false, done: 'Sent.', error: '' });

    await expect(request.run(() => Promise.reject(new Error('refused')))).resolves.toBe(false);
    expect(request).toMatchObject({ busy: false, done: '', error: 'refused' });
  });

  it('drops the answer of a request made before a reset or another request', async () => {
    const request = new CreatorRequest();
    let finish: (said: string) => void = () => {};
    const first = request.run(() => new Promise((resolve) => (finish = resolve)));
    const second = request.run(async () => 'Second.');
    await second;
    finish('First.');

    await expect(first).resolves.toBe(false);
    expect(request).toMatchObject({ busy: false, done: 'Second.' });

    let fail: (reason: Error) => void = () => {};
    const third = request.run(() => new Promise((_, reject) => (fail = reject)));
    request.reset();
    fail(new Error('late'));
    await expect(third).resolves.toBe(false);
    expect(request).toMatchObject({ busy: false, done: '', error: '' });
  });
});
