import fs from 'node:fs'
import { join } from 'node:path'
import { createRequire } from 'node:module'
import { hash } from './digest.mjs'
import { themes } from './schema.mjs'
const require = createRequire(import.meta.url)
const builds = join(import.meta.dirname, 'builds')
if (!fs.existsSync(builds)) throw Error('No builds yet. Run `node build.mjs ../.. m2 HEAD` first.')
export const catalog = new Map()
export function refreshCatalog() {
  if (!fs.existsSync(builds)) return catalog
  for (const id of fs.readdirSync(builds)) {
    if (catalog.has(id)) continue
    const root = join(builds, id)
    const manifestPath = join(root, 'manifest.json')
    if (!fs.existsSync(manifestPath)) continue
    const meta = JSON.parse(fs.readFileSync(manifestPath))
    if (id !== meta.id || !/^[a-z0-9][a-z0-9_-]{0,31}$/.test(id)) throw Error('Invalid manifest')
    // The set of installed palettes belongs to the chosen firmware snapshot.
    meta.themes = themes.filter(
      (name) => name === 'classic' || fs.existsSync(join(root, 'data/themes', name, 'theme.json')),
    )
    catalog.set(id, { meta, root })
  }
  return catalog
}
refreshCatalog()
// Decode only the reports understood by the scripted Hub (rf_proto.h).
function decode(bytes) {
  const report_hex = Buffer.from(bytes).toString('hex')
  const p = Buffer.from(bytes.subarray(7))
  const str = (offset, n) => p.toString('utf8', offset, offset + n).split('\0')[0]
  switch (bytes[5]) {
    case 0x13:
      return { report_hex, kind: 'device', id: str(0, 4), index: p[4], label: str(5, 20) }
    case 0x14:
      return {
        report_hex,
        kind: 'button',
        id: str(20, 5),
        index: p.readUInt16BE(),
        label: str(3, 16),
        value: p[2],
        counter: p[19],
      }
    case 0x15:
      return { report_hex, kind: 'start', id: str(0, 12) }
    case 0x16:
      return {
        report_hex,
        kind: p[23] & 2 ? 'favorite' : 'command',
        id: str(0, 10),
        index: p[10],
        label: str(11, 12),
        value: p[23],
      }
    default:
      return { report_hex, kind: 'unsupported' }
  }
}
export async function firmware(id, options, onEvent, fixture = 'five') {
  if (!catalog.has(id)) refreshCatalog()
  const { root, meta } = catalog.get(id)
  const theme = options.theme ?? 'dark'
  if (!meta.themes.includes(theme)) throw Error('missing_theme')
  if (hash(root, ['firmware.js']) !== meta.firmware || hash(root, ['data']) !== meta.assets)
    throw Error('build_changed')
  const m = await require(join(root, 'firmware.js'))({
    print: () => {},
    printErr: () => {},
    onEvent,
    onPacket: (b) => onEvent(decode(b)),
  })
  function load(dir) {
    m.FS.mkdirTree('/r/' + dir)
    for (const f of fs.readdirSync(join(root, dir), { withFileTypes: true })) {
      const path = dir + '/' + f.name
      if (f.isDirectory()) load(path)
      else if (f.isFile()) m.FS.writeFile('/r/' + path, fs.readFileSync(join(root, path)))
    }
  }
  load('data')
  // Faults are applied to private MEMFS copies only.
  if (theme !== 'classic' && (options.icons === 'missing' || options.icons === 'corrupt')) {
    const { assets } = JSON.parse(
      m.FS.readFile('/r/data/themes/' + theme + '/theme.json', { encoding: 'utf8' }),
    )
    const dir = '/r/data/themes/' + (meta.themes.includes(assets) ? assets : theme) + '/icons/'
    for (const name of m.FS.readdir(dir).filter((n) => n.endsWith('.png'))) {
      if (options.icons === 'missing') m.FS.unlink(dir + name)
      else m.FS.writeFile(dir + name, new Uint8Array([137, 80, 78, 71, 13, 10, 26, 10]))
    }
  }
  const file = '/r/data/remote_rf_config.json'
  if (fixture === 'theatre') {
    const theatre = '/r/data/fixture-theatre.json'
    if (m.FS.analyzePath(theatre).exists) {
      m.FS.writeFile(file, m.FS.readFile(theatre))
    }
  }
  if (options.content && options.content !== 'normal') {
    const config = JSON.parse(m.FS.readFile(file, { encoding: 'utf8' }))
    if (options.content === 'mixed') config.activities[1].name = 'Shield TV · קולנוע ביתי 4K'
    if (options.content === 'empty_commands') config.buttons = []
    if (options.content === 'partial') config.devices = config.devices.slice(0, 1)
    m.FS.writeFile(file, JSON.stringify(config))
  }
  m.ccall(
    'setup',
    null,
    ['string', 'string', 'string', 'string', 'number', 'number', 'number'],
    [
      theme,
      options.layout ?? 'list',
      options.font ?? 'large',
      options.language ?? 'en',
      +(options.confirm ?? true),
      +(options.pages ?? true),
      +(options.physical_nav ?? false),
    ],
  )
  return {
    read: () => JSON.parse(m.ccall('inspect', 'string', [], [])),
    raw: () => Buffer.from(m.HEAPU8.subarray(m._pixels(), m._pixels() + 153600)),
    key: m._key,
    touch: m._touch,
    tick: m._tick,
    hit: m._hit,
    inject: m._inject,
    matchesPop(from, to) {
      const p = m._malloc(307200)
      try {
        m.HEAPU8.set(from, p)
        m.HEAPU8.set(to, p + 153600)
        return !!m._matches_pop(p, p + 153600)
      } finally {
        m._free(p)
      }
    },
  }
}
