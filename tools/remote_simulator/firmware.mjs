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
  let drySink = null
  const m = await require(join(root, 'firmware.js'))({
    print: () => {},
    printErr: () => {},
    onEvent: (e) => (drySink ? drySink.push(e) : onEvent(e)),
    onPacket: (b) => {
      const ev = decode(b)
      if (drySink) drySink.push(ev)
      else onEvent(ev)
    },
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
  function dryTap(x, y) {
    const snap = m.HEAPU8.slice()
    const before = JSON.parse(m.ccall('inspect', 'string', [], []))
    const emitted = []
    drySink = emitted
    try {
      m._touch(0, x, y)
      m._touch(2, x, y)
      const after = JSON.parse(m.ccall('inspect', 'string', [], []))
      return { before, after, emitted }
    } finally {
      drySink = null
      m.HEAPU8.set(snap)
    }
  }
  function probeOverlayRegions(overlay) {
    const sigAt = (x, y) => {
      const { before, after, emitted } = dryTap(x, y)
      const cmd = emitted.find((e) => e.kind && e.kind !== 'present' && e.kind !== 'input')
      if (cmd) return { key: 'cmd:' + cmd.kind + ':' + (cmd.label ?? cmd.id ?? ''), kind: overlay, dispatch: 'overlay_cmd', label: cmd.label || cmd.kind }
      if (after.view !== before.view || after.settings_page !== before.settings_page || after.device !== before.device)
        return { key: 'nav:' + after.view + ':' + after.settings_page + ':' + after.device, kind: overlay, dispatch: 'goto_' + after.view, label: after.view }
      if (after.selected !== before.selected)
        return { key: 'sel:' + after.selected, kind: overlay, dispatch: 'select', label: 'Row ' + after.selected }
      return null
    }
    const dismissKeys = new Set()
    for (const [cx, cy] of [[2, 318], [238, 318], [238, 160]]) {
      const s = sigAt(cx, cy)
      if (s && s.dispatch.startsWith('goto_')) dismissKeys.add(s.key)
    }
    const found = new Map()
    const stepX = 16, stepY = 8
    for (let y = 4; y < 320; y += stepY) {
      for (let x = 8; x < 240; x += stepX) {
        const s = sigAt(x, y)
        if (!s || dismissKeys.has(s.key)) continue
        const cur = found.get(s.key)
        if (!cur) found.set(s.key, { ...s, x0: x, y0: y, x1: x, y1: y, pixels: 1 })
        else {
          cur.x0 = Math.min(cur.x0, x); cur.x1 = Math.max(cur.x1, x)
          cur.y0 = Math.min(cur.y0, y); cur.y1 = Math.max(cur.y1, y)
          cur.pixels++
        }
      }
    }
    let idx = 0
    return [...found.values()]
      .filter((r) => r.pixels >= 2 || r.dispatch !== 'goto_commands')
      .map((r) => {
        const cx = Math.round((r.x0 + r.x1) / 2)
        let y0 = r.y0, y1 = r.y1
        while (y0 > 0 && sigAt(cx, y0 - 1)?.key === r.key) y0--
        while (y1 < 319 && sigAt(cx, y1 + 1)?.key === r.key) y1++
        const cy = Math.round((y0 + y1) / 2)
        let x0 = r.x0, x1 = r.x1
        while (x0 > 0 && sigAt(x0 - 1, cy)?.key === r.key) x0--
        while (x1 < 239 && sigAt(x1 + 1, cy)?.key === r.key) x1++
        return {
          kind: r.kind,
          index: idx++,
          label: r.label,
          dispatch: r.dispatch,
          x: x0,
          y: y0,
          w: x1 - x0 + 1,
          h: y1 - y0 + 1,
          pixels: (x1 - x0 + 1) * (y1 - y0 + 1),
          source: 'dry_tap',
        }
      })
  }
  function probe(qx = -1, qy = -1) {
    if (!m._probe_ui) return { view: '', screen_on: true, locked: false, overlay_active: null, regions: [] }
    const data = JSON.parse(m.ccall('probe_ui', 'string', ['number', 'number'], [qx, qy]))
    if (data.screen_on && !data.locked && data.overlay_active) {
      data.regions = probeOverlayRegions(data.overlay_active)
      if (data.point && data.point.kind === null) {
        const hit = data.regions.find((r) => qx >= r.x && qx < r.x + r.w && qy >= r.y && qy < r.y + r.h)
        if (hit) Object.assign(data.point, { kind: hit.kind, index: hit.index, label: hit.label, dispatch: hit.dispatch })
      }
    } else if (data.screen_on && !data.locked) {
      if (data.view === 'devices' && data.device >= 0) {
        data.regions = data.regions.filter((r) => {
          if (r.kind !== 'device_cmd') return true
          const { before, after, emitted } = dryTap(Math.round(r.x + r.w / 2), Math.round(r.y + r.h / 2))
          return (
            emitted.some((e) => e.kind !== 'present' && e.kind !== 'input') ||
            after.view !== before.view ||
            after.device !== before.device ||
            after.selected !== before.selected ||
            after.dirty === 1
          )
        })
      }
      if (data.pairable_heading) {
        const hd = data.regions.find((r) => r.kind === 'heading')
        if (hd) {
          let pairX = -1
          const cy = Math.round(hd.y + hd.h / 2)
          for (let x = hd.x + hd.w - 4; x >= hd.x; x -= 4) {
            const { after } = dryTap(x, cy)
            if (after.view === 'netpair' || after.device === data.device) pairX = x
            else break
          }
          if (pairX >= hd.x && pairX < hd.x + hd.w - 4) {
            let exact = pairX
            while (exact > hd.x) {
              const { after } = dryTap(exact - 1, cy)
              if (after.view === 'netpair' || after.device === data.device) exact--
              else break
            }
            const origW = hd.w
            hd.w = exact - hd.x
            data.regions.push({
              kind: 'pair_action',
              index: 0,
              label: 'Pair',
              dispatch: 'open_netpair',
              x: exact,
              y: hd.y,
              w: hd.x + origW - exact,
              h: hd.h,
              pixels: (hd.x + origW - exact) * hd.h,
              source: 'dry_tap',
            })
          }
        }
      }
    }
    return data
  }
  return {
    read: () => JSON.parse(m.ccall('inspect', 'string', [], [])),
    raw: () => Buffer.from(m.HEAPU8.subarray(m._pixels(), m._pixels() + 153600)),
    key: m._key,
    touch: m._touch,
    tick: m._tick,
    hit: m._hit,
    inject: m._inject,
    dryTap,
    probe,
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
