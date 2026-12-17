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

/** The two methods of a Hub client's mock that {@link holdNextCall} uses. */
interface HoldableMock {
  getMockImplementation(): Answer | undefined;
  mockImplementationOnce(answer: Answer): unknown;
}

/**
 * Holds the next call of `mock` until the returned function lets it go, as a Hub that has not
 * answered yet; the call then answers as the mock would have, or rejects with `failure`.
 */
export function holdNextCall(mock: HoldableMock, failure?: Error): () => void {
  let release = () => {};
  const held = new Promise<void>((done) => (release = done));
  const answer = mock.getMockImplementation();
  mock.mockImplementationOnce(async (...args) => {
    await held;
    if (failure) throw failure;
    return answer?.(...args);
  });
  return release;
}
