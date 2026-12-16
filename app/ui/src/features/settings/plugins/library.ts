const clean = (s: unknown) => (typeof s === 'string' ? s.trim() : '');

const fold = (text: string) =>
  text.normalize('NFKD').replace(/\p{M}/gu, '').toLowerCase().replace(/[-_]+/g, ' ');

const record = (v: unknown) => !!v && typeof v === 'object' && !Array.isArray(v);

type Details = {
  kind?: string;
  device_definition?: { display_name?: string };
  author?: string;
};
type Entry = Details & {
  id: string;
  name?: string;
  description?: string;
  version?: string;
  manifest?: Details;
};
export function pluginInfo(p: Entry) {
  const manifest = p.manifest || {};
  const declared = p.kind ?? manifest.kind;
  const device = p.device_definition ?? manifest.device_definition;
  // docs/PLUGINS.md: an installed manifest without a kind means a device.
  // A marketplace row without a manifest or type stays in All.
  const conflict = p.kind != null && manifest.kind != null && p.kind !== manifest.kind;
  const kind = conflict
    ? ''
    : declared === 'remote' || declared === 'device'
      ? declared
      : declared === undefined && (record(p.manifest) || record(device))
        ? 'device'
        : '';
  const title = clean(p.name) || clean(p.id);
  const search = fold(
    [title, p.id, p.description, p.author ?? manifest.author, device?.display_name, p.version]
      .map(clean)
      .join(' '),
  );
  return { kind, search };
}

export function matchesPlugin(p: Entry, kind: string, search: string) {
  const info = pluginInfo(p);
  return (
    (!kind || info.kind === kind) &&
    fold(search)
      .trim()
      .split(/\s+/)
      .every((word) => info.search.includes(word))
  );
}
