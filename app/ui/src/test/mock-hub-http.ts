import { vi, type Mock } from 'vitest';
import type { HubHttpClient } from '../lib/services/http';

type Answer = (...args: never[]) => Promise<unknown>;

/**
 * A Hub client whose `get` and `post` answer as the test says: typed as the app's client, so a
 * service or a screen takes it as it is, and as mocks, so the test reads and changes their calls.
 */
export function mockHubHttp<Get extends Answer, Post extends Answer>(
  get: Get,
  post: Post,
): HubHttpClient & { get: Mock<Get>; post: Mock<Post> } {
  return { baseUrl: '', get: vi.fn(get), post: vi.fn(post) } as unknown as HubHttpClient & {
    get: Mock<Get>;
    post: Mock<Post>;
  };
}
