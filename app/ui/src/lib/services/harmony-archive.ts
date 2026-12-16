import { isRecord } from '../util/guards';
import { JsonMirror } from './json-mirror';

/**
 * The Logitech Harmony IR archive (github.com/pickysysadmin/logitech-harmony-ir-archive), read
 * on demand as the legacy client does (android-app/src/irdb.js): manufacturers, then a
 * manufacturer's models, a model's device file and its codeset. Untrusted: read with guards.
 */
export const HARMONY_ARCHIVE_SOURCES = [
  'https://cdn.jsdelivr.net/gh/pickysysadmin/logitech-harmony-ir-archive@main/',
  'https://raw.githubusercontent.com/pickysysadmin/logitech-harmony-ir-archive/main/',
] as const;

export interface ArchiveManufacturer {
  readonly name: string;
  /** Its folder under `devices/`. */
  readonly slug: string;
  /** How many models it has. */
  readonly count: number;
}

export interface ArchiveModel {
  readonly model: string;
  readonly file: string;
}

/** A model's device file: what it is, its power and input commands and its codeset. */
export interface ArchiveDevice {
  readonly manufacturer: string;
  readonly model: string;
  readonly deviceType: number;
  readonly codeset: string;
  /** `discrete` (on and off) or `toggle`, with the commands of each. */
  readonly power: { readonly type: string; readonly on: string[]; readonly off: string[] };
  readonly inputs: string[];
  readonly powerOnDelayMs?: number;
}

export interface ArchiveCommand {
  readonly name: string;
  /** Pronto hex, else the Harmony keycode, as the Hub sends either. */
  readonly code: string;
  readonly protocol?: string;
}

const text = (value: unknown): string => (typeof value === 'string' ? value.trim() : '');
const texts = (value: unknown): string[] =>
  Array.isArray(value) ? value.map(text).filter((each) => each !== '') : [];
const list = (value: unknown): Record<string, unknown>[] =>
  Array.isArray(value) ? value.filter(isRecord) : [];

/** A path inside the archive: its own folders and files, nothing that leaves it. */
const safePath = (path: string): boolean =>
  /^[\w.\-/ &']+$/.test(path) && !path.split('/').includes('..');

export function readManufacturers(data: unknown): ArchiveManufacturer[] {
  return list(data)
    .map((entry) => ({ name: text(entry.n), slug: text(entry.s), count: Number(entry.c) || 0 }))
    .filter(({ name, slug }) => name !== '' && slug !== '' && safePath(slug));
}

export function readModels(data: unknown): ArchiveModel[] {
  return list(data)
    .map((entry) => ({ model: text(entry.m), file: text(entry.f) }))
    .filter(({ model, file }) => model !== '' && /^[^/]+\.json$/.test(file) && safePath(file));
}

export function readDevice(data: unknown): ArchiveDevice | null {
  if (!isRecord(data)) return null;
  const codeset = text(data.codeset).replace(/^\//, '');
  if (!codeset || !safePath(codeset)) return null;
  const power = isRecord(data.power) ? data.power : {};
  const inputs = isRecord(data.inputs)
    ? list(data.inputs.list).map((entry) => text(entry.name))
    : [];
  const delay = isRecord(data.timing) ? Number(data.timing.powerOnDelay) : NaN;
  return {
    manufacturer: text(data.manufacturer),
    model: text(data.model),
    deviceType: Number(data.deviceType) || 0,
    codeset,
    power: { type: text(power.type), on: texts(power.on), off: texts(power.off) },
    inputs: inputs.filter((name) => name !== ''),
    ...(Number.isFinite(delay) && { powerOnDelayMs: delay }),
  };
}

export function readCodeset(data: unknown): ArchiveCommand[] {
  const commands = isRecord(data) ? list(data.commands) : [];
  return commands
    .map((entry) => {
      const protocol = text(entry.protocol);
      return {
        name: text(entry.name),
        code: text(entry.pronto) || text(entry.keycode),
        ...(protocol && { protocol }),
      };
    })
    .filter(({ name, code }) => name !== '' && code !== '');
}

/** The archive, each file read once per object. */
export class HarmonyArchive {
  private readonly mirror: JsonMirror;

  constructor(download?: typeof fetch) {
    this.mirror = new JsonMirror(HARMONY_ARCHIVE_SOURCES, download);
  }

  async manufacturers(): Promise<ArchiveManufacturer[]> {
    return readManufacturers(await this.mirror.file('index.json'));
  }

  async models(manufacturer: ArchiveManufacturer): Promise<ArchiveModel[]> {
    return readModels(await this.mirror.file(`devices/${manufacturer.slug}/index.json`));
  }

  async device(manufacturer: ArchiveManufacturer, model: ArchiveModel): Promise<ArchiveDevice> {
    const device = readDevice(await this.mirror.file(`devices/${manufacturer.slug}/${model.file}`));
    if (!device) throw new Error('The archive has no codeset for this model');
    return device;
  }

  async codeset(device: ArchiveDevice): Promise<ArchiveCommand[]> {
    return readCodeset(await this.mirror.file(device.codeset));
  }
}

let appArchive: HarmonyArchive | null = null;

/** The app's archive, created on first use: what it read serves every screen. */
export function appHarmonyArchive(): HarmonyArchive {
  appArchive ??= new HarmonyArchive();
  return appArchive;
}
