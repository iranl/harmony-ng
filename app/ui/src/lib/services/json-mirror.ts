/** How long a file may take, per mirror. */
const FETCH_TIMEOUT_MS = 10_000;

/**
 * JSON files read on demand from mirrors on the Internet (jsDelivr, else raw.githubusercontent):
 * each file once per mirror object, from the first mirror that answers; a failed file is tried
 * again next time. `no-cache` asks the CDN whether its copy changed (jsDelivr keeps a file 7
 * days). What comes back is untrusted: the caller reads it with guards.
 */
export class JsonMirror {
  private readonly files = new Map<string, Promise<unknown>>();

  constructor(
    private readonly sources: readonly string[],
    private readonly download: typeof fetch = (...args) => globalThis.fetch(...args),
  ) {}

  file(path: string): Promise<unknown> {
    let pending = this.files.get(path);
    if (!pending) {
      pending = this.fetchFile(path);
      pending.catch(() => this.files.delete(path));
      this.files.set(path, pending);
    }
    return pending;
  }

  private async fetchFile(path: string): Promise<unknown> {
    let lastError: unknown = null;
    for (const base of this.sources) {
      try {
        const response = await this.download(base + path, {
          cache: 'no-cache',
          signal: AbortSignal.timeout(FETCH_TIMEOUT_MS),
        });
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        return await response.json();
      } catch (error) {
        lastError = error;
      }
    }
    // Every mirror failed: the last one's reason (each is tried once per call).
    throw lastError;
  }
}
