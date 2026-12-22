/** How long a file may take, per mirror. */
const FETCH_TIMEOUT_MS = 10_000;

/**
 * Files read on demand from mirrors on the Internet (jsDelivr, else raw.githubusercontent): each
 * file once per mirror object, from the first mirror that answers; a failed file is tried again
 * next time. `no-cache` asks the CDN whether its copy changed (jsDelivr keeps a file 7 days). What
 * comes back is untrusted: the caller reads it with guards.
 */
export class Mirror {
  private readonly files = new Map<string, Promise<unknown>>();

  constructor(
    private readonly sources: readonly string[],
    private readonly download: typeof fetch = (...args) => globalThis.fetch(...args),
  ) {}

  /** A JSON file, parsed. */
  json(path: string): Promise<unknown> {
    return this.file(`json:${path}`, () => this.fetchFile(path, (response) => response.json()));
  }

  /** A text file. */
  text(path: string): Promise<string> {
    return this.file(`text:${path}`, () => this.fetchFile(path, (response) => response.text()));
  }

  private file<T>(key: string, read: () => Promise<T>): Promise<T> {
    let pending = this.files.get(key) as Promise<T> | undefined;
    if (!pending) {
      pending = read();
      pending.catch(() => this.files.delete(key));
      this.files.set(key, pending);
    }
    return pending;
  }

  private async fetchFile<T>(path: string, read: (response: Response) => Promise<T>): Promise<T> {
    let lastError: unknown = null;
    for (const base of this.sources) {
      try {
        const response = await this.download(base + path, {
          cache: 'no-cache',
          signal: AbortSignal.timeout(FETCH_TIMEOUT_MS),
        });
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        return await read(response);
      } catch (error) {
        lastError = error;
      }
    }
    // Every mirror failed: the last one's reason (each is tried once per call).
    throw lastError;
  }
}
