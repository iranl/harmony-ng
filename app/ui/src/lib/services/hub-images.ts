import { blobToDataUrl } from '../icons/customIconProcessor';
import type { HubHttpClient } from './http';

export type HubImageHttp = Pick<HubHttpClient, 'baseUrl' | 'getBlob'>;

/** Requests at a time: a Hub is a small computer, and a grid shows dozens of icons at once. */
const PARALLEL = 4;
/** Length of all the images kept, as `data:` addresses: some 300 icons of 10 KB. */
const MAX_KEPT_LENGTH = 4 * 1024 * 1024;

/**
 * Images of a Hub that does not serve the page, read through its client. An `<img>` cannot show
 * them: the Hub refuses what another site's page asks for (docs/API.md, "Requests from web pages")
 * and the content security policy of index.html only lets `data:` images in. The last ones read are
 * kept, so scrolling back asks the Hub nothing.
 */
export class HubImages {
  /** By address, the one used longest ago first. */
  private readonly kept = new Map<string, string>();
  private keptLength = 0;
  private running = 0;
  private readonly waiting: (() => void)[] = [];

  constructor(private readonly maxKeptLength = MAX_KEPT_LENGTH) {}

  /** The image as a `data:` address. `address` is a path of the Hub, or starts with its origin. */
  async load(http: HubImageHttp, address: string, signal: AbortSignal): Promise<string> {
    const base = http.baseUrl;
    const path = address.startsWith(base) ? address.slice(base.length) : address;
    const key = base + path;
    const known = this.kept.get(key);
    if (known !== undefined) {
      this.kept.delete(key);
      this.kept.set(key, known);
      return known;
    }

    await this.turn(signal);
    try {
      // Another Hub was chosen while this image waited: its client would ask that one.
      if (http.baseUrl !== base) throw new Error('The image is of another Hub');
      const image = await blobToDataUrl(await http.getBlob(path, { signal }));
      this.keep(key, image);
      return image;
    } finally {
      this.next();
    }
  }

  private keep(key: string, image: string): void {
    // The same image may have been read twice at a time.
    this.keptLength += image.length - (this.kept.get(key)?.length ?? 0);
    this.kept.set(key, image);
    for (const [oldest, { length }] of this.kept) {
      if (this.keptLength <= this.maxKeptLength) return;
      this.kept.delete(oldest);
      this.keptLength -= length;
    }
  }

  /** Resolves when a request may start; rejects, and gives up its place, once aborted. */
  private async turn(signal: AbortSignal): Promise<void> {
    signal.throwIfAborted();
    if (this.running < PARALLEL) {
      this.running += 1;
      return;
    }
    await new Promise<void>((resolve, reject) => {
      const giveUp = () => {
        this.waiting.splice(this.waiting.indexOf(start), 1);
        reject(signal.reason);
      };
      const start = () => {
        signal.removeEventListener('abort', giveUp);
        resolve();
      };
      this.waiting.push(start);
      signal.addEventListener('abort', giveUp, { once: true });
    });
  }

  /** Hands the place of a finished request to the one that has waited longest. */
  private next(): void {
    const start = this.waiting.shift();
    if (start) start();
    else this.running -= 1;
  }
}

/** The app's images, shared by every screen. */
export const hubImages = new HubImages();
