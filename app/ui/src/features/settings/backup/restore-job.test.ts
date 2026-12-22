import { describe, expect, it } from 'vitest';
import { bundleFixture, safeBundleFixture } from '../../../test/fixtures/backup';
import { mockHubHttp } from '../../../test/mock-hub-http';
import { HubError, type HubHttpClient } from '../../../lib/services/http';
import { RestoreJob } from './restore-job.svelte';

type Get = (path: string) => Promise<unknown>;
type Post = (path: string, body: Record<string, unknown>) => Promise<unknown>;

function hub(post: () => Promise<unknown>, stored: () => Promise<unknown>, baseUrl = '') {
  const http = mockHubHttp<Get, Post>(async () => stored(), post);
  return Object.assign(http, { baseUrl }) as HubHttpClient & typeof http;
}

describe('RestoreJob', () => {
  it('restores, reads the Hub files back and compares them with the file', async () => {
    const http = hub(
      async () => ({ ok: true, message: 'Restored successfully' }),
      async () => bundleFixture(),
    );
    const job = new RestoreJob();
    await job.restore(http, 'bundle', bundleFixture(), false);

    expect(http.get.mock.calls.map((call) => call[0])).toEqual(['/export/bundle?secrets=1']);
    expect(job.phase).toMatchObject({
      phase: 'done',
      checkError: '',
      comparison: { differing: [], kept: ['wifi', 'network'] },
    });
  });

  it('compares a file without the passwords as the Hub stores it, and keeps what became of them', async () => {
    const secrets = { kept: [{ section: 'wifi' }], missing: [], removed: [] };
    const http = hub(
      async () => ({ ok: true, secrets }),
      async () => bundleFixture(),
    );
    const job = new RestoreJob();
    await job.restore(http, 'bundle', safeBundleFixture(), false);

    expect(job.phase).toMatchObject({
      phase: 'done',
      comparison: { differing: [], kept: ['network'] },
      secrets,
    });
  });

  it('reads nothing back when the Hub refused the file', async () => {
    const http = hub(
      async () => {
        throw new HubError('http', "Import refused, nothing was changed: 'devices' is not valid", {
          status: 400,
        });
      },
      async () => bundleFixture(),
    );
    const job = new RestoreJob();
    await job.restore(http, 'devices', bundleFixture().devices, false);

    expect(job.phase).toEqual({
      phase: 'refused',
      message: "Import refused, nothing was changed: 'devices' is not valid",
    });
    expect(http.get).not.toHaveBeenCalled();
  });

  it('says what the Hub has after a failed write, which may be partial', async () => {
    const stored = { ...bundleFixture(), settings: { hub_name: 'Before' } };
    const http = hub(
      async () => {
        throw new HubError('http', 'Import failed: could not write the files', { status: 500 });
      },
      async () => stored,
    );
    const job = new RestoreJob();
    await job.restore(http, 'bundle', bundleFixture(), true);

    expect(job.phase).toMatchObject({
      phase: 'failed',
      message: 'Import failed: could not write the files',
      comparison: { differing: ['settings'] },
    });
  });

  it('compares after sign-in when the restore ended the session', async () => {
    let signedOut = true;
    const http = hub(
      async () => ({ ok: true, auth_enabled: true }),
      async () => {
        if (signedOut) throw new HubError('unauthorized', 'Unauthorized', { status: 401 });
        return 'admin:hash\n';
      },
    );
    const job = new RestoreJob();
    await job.restore(http, 'auth', 'admin:hash\n', false);
    expect(job.phase).toEqual({ phase: 'sign-in' });

    signedOut = false;
    await job.check(http);
    expect(job.phase).toMatchObject({
      phase: 'done',
      signInOn: true,
      comparison: { unchecked: ['auth'] },
    });
  });

  it('keeps the restore when its files cannot be read back, to check again', async () => {
    let reachable = false;
    const http = hub(
      async () => ({ ok: true }),
      async () => {
        if (!reachable) throw new HubError('timeout', 'The Hub did not answer');
        return bundleFixture().devices;
      },
    );
    const job = new RestoreJob();
    await job.restore(http, 'devices', bundleFixture().devices, false);
    expect(job.phase).toMatchObject({
      phase: 'done',
      comparison: null,
      checkError: 'The Hub did not answer',
    });

    reachable = true;
    await job.check(http);
    expect(job.phase).toMatchObject({ phase: 'done', comparison: { matching: ['devices'] } });
  });

  it('drops a pending check once another Hub is chosen', async () => {
    const job = new RestoreJob();
    const signedOut = async () => {
      throw new HubError('unauthorized', 'Unauthorized', { status: 401 });
    };
    await job.restore(
      hub(async () => ({ ok: true }), signedOut),
      'auth',
      'x',
      false,
    );
    const other = hub(
      async () => ({ ok: true }),
      async () => 'x',
      'http://192.0.2.30:8089',
    );

    await job.check(other);
    expect(job.phase).toEqual({ phase: 'idle' });
    expect(other.get).not.toHaveBeenCalled();
  });
});
