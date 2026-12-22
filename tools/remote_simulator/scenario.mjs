import { sha, png } from './frame.mjs'

// All timestamps are relative to a new manual clock, independent of the observed session.
const tap = { type: 'tap', x: 120, y: 64 }
export function scenario(home, checkpoints) {
  const frames = []
  function snap(name) {
    if (!checkpoints.includes(name)) return
    const raw = home.f.raw()
    const state = { ...home.f.read(), equipment: structuredClone(home.equipment), light: home.light }
    const events = home.log.slice()
    const summary = {
      name,
      ms: home.ms,
      raw_sha256: sha(raw),
      state,
      event_sha256: sha(JSON.stringify(events)),
    }
    frames.push({ raw, summary, events })
  }
  snap('home')
  home.input(tap, 'trace')
  snap('confirm')
  home.input(tap, 'trace')
  // Compare after the full 800 ms switch and the arrival animation on the same timeline.
  home.advance({ ms: 1200 })
  snap('commands')
  home.input({ type: 'swipe', x: 190, y: 150, to_x: 80, to_y: 150, duration_ms: 128 }, 'trace')
  home.advance({ frames: 3 })
  snap('motion')
  home.advance({ ms: 240 })
  snap('numpad')
  home.input({ type: 'key', key: home.config.model === 'Elite' ? 'Devices' : 'Home' }, 'trace')
  home.advance({ ms: 300 })
  snap('devices')
  return frames
}

function diff(a, b) {
  let x = 240,
    y = 320,
    right = 0,
    bottom = 0,
    count = 0
  const panels = Buffer.alloc(720 * 320 * 2)
  for (let row = 0; row < 320; row++) {
    const i = row * 480
    a.copy(panels, i * 3, i, i + 480)
    b.copy(panels, i * 3 + 480, i, i + 480)
    for (let col = 0; col < 240; col++) {
      if (a.readUInt16LE(i + col * 2) === b.readUInt16LE(i + col * 2)) continue
      count++
      x = Math.min(x, col)
      y = Math.min(y, row)
      right = Math.max(right, col)
      bottom = Math.max(bottom, row)
      panels.writeUInt16LE(0xfd24, i * 3 + 960 + 2 * col)
    }
  }
  return { count, rect: count ? { x, y, width: right - x + 1, height: bottom - y + 1 } : null, panels }
}
export function analyzeDiff(a, b) {
  let x = 240,
    y = 320,
    right = 0,
    bottom = 0,
    count = 0,
    bandOnly = 0,
    structural = 0,
    maxDelta = 0
  const panels = Buffer.alloc(720 * 320 * 2)
  const heatmap = Buffer.alloc(240 * 320 * 2)
  for (let row = 0; row < 320; row++) {
    const i = row * 480
    a.copy(panels, i * 3, i, i + 480)
    b.copy(panels, i * 3 + 480, i, i + 480)
    for (let col = 0; col < 240; col++) {
      const pa = a.readUInt16LE(i + col * 2)
      const pb = b.readUInt16LE(i + col * 2)
      if (pa === pb) {
        const rb = ((pb >> 11) << 3) | (pb >> 13)
        const gb = (((pb >> 5) & 63) << 2) | ((pb >> 9) & 3)
        const bb = ((pb & 31) << 3) | ((pb & 31) >> 2)
        const luma = Math.round((0.299 * rb + 0.587 * gb + 0.114 * bb) * 0.22)
        const gray = ((luma & 0xf8) << 8) | ((luma & 0xfc) << 3) | (luma >> 3)
        heatmap.writeUInt16LE(gray, i + col * 2)
        panels.writeUInt16LE(gray, i * 3 + 960 + 2 * col)
        continue
      }
      count++
      const dr5 = Math.abs((pa >> 11) - (pb >> 11))
      const dg6 = Math.abs(((pa >> 5) & 63) - ((pb >> 5) & 63))
      const db5 = Math.abs((pa & 31) - (pb & 31))
      const maxLsb = Math.max(dr5, dg6, db5)
      const max8 = Math.max(dr5 * 8, dg6 * 4, db5 * 8)
      if (max8 > maxDelta) maxDelta = Math.min(255, max8)
      let hc
      if (maxLsb <= 2) {
        bandOnly++
        hc = 0x2edf
      } else {
        structural++
        hc = maxLsb <= 10 ? 0xfda0 : 0xf94d
      }
      heatmap.writeUInt16LE(hc, i + col * 2)
      panels.writeUInt16LE(hc, i * 3 + 960 + 2 * col)
      if (col < x) x = col
      if (col > right) right = col
      if (row < y) y = row
      if (row > bottom) bottom = row
    }
  }
  const rect = count ? { x, y, width: right - x + 1, height: bottom - y + 1 } : null
  if (rect) {
    const outline = 0xffe0
    for (let col = rect.x; col < rect.x + rect.width; col++) {
      heatmap.writeUInt16LE(outline, (rect.y * 240 + col) * 2)
      heatmap.writeUInt16LE(outline, ((rect.y + rect.height - 1) * 240 + col) * 2)
      panels.writeUInt16LE(outline, (rect.y * 720 + 480 + col) * 2)
      panels.writeUInt16LE(outline, ((rect.y + rect.height - 1) * 720 + 480 + col) * 2)
    }
    for (let row = rect.y; row < rect.y + rect.height; row++) {
      heatmap.writeUInt16LE(outline, (row * 240 + rect.x) * 2)
      heatmap.writeUInt16LE(outline, (row * 240 + rect.x + rect.width - 1) * 2)
      panels.writeUInt16LE(outline, (row * 720 + 480 + rect.x) * 2)
      panels.writeUInt16LE(outline, (row * 720 + 480 + rect.x + rect.width - 1) * 2)
    }
  }
  return {
    changed_pixels: count,
    pct_changed: Number(((count / 76800) * 100).toFixed(2)),
    band_only_pixels: bandOnly,
    structural_pixels: structural,
    max_delta: maxDelta,
    rect,
    a_png: png(a, 1, 240, 320).toString('base64'),
    b_png: png(b, 1, 240, 320).toString('base64'),
    heatmap_png: png(heatmap, 1, 240, 320).toString('base64'),
    png: png(panels, 1, 720, 320).toString('base64'),
  }
}

export async function compareLiveBookmark(runtime, applyBookmarkFn, bookmark, buildA, buildB) {
  const { state: sa } = await applyBookmarkFn(runtime, 'cmp', null, bookmark, buildA)
  const rawA = runtime.homes.get(sa.session_id).f.raw()
  await runtime.run('cmp', 'close', { session_id: sa.session_id })
  const { state: sb } = await applyBookmarkFn(runtime, 'cmp', null, bookmark, buildB)
  const rawB = runtime.homes.get(sb.session_id).f.raw()
  await runtime.run('cmp', 'close', { session_id: sb.session_id })
  return { build_a: buildA, build_b: buildB, bookmark, ...analyzeDiff(rawA, rawB) }
}
export function compare(left, right) {
  let preview
  const checkpoints = left.map((a, i) => {
    const b = right[i]
    const { count, rect, panels } = diff(a.raw, b.raw)
    if (!preview || (!preview.count && count)) preview = { count, panels, name: a.summary.name }
    const state_fields = Object.keys(a.summary.state).filter(
      (k) => JSON.stringify(a.summary.state[k]) !== JSON.stringify(b.summary.state[k]),
    )
    const first = a.events.findIndex((e, j) => JSON.stringify(e) !== JSON.stringify(b.events[j]))
    const n = first < 0 ? a.events.length : first
    return {
      name: a.summary.name,
      changed_pixels: count,
      rect,
      state_fields,
      a: a.summary.raw_sha256,
      b: b.summary.raw_sha256,
      first_event_difference:
        a.summary.event_sha256 === b.summary.event_sha256 ? null : [a.events[n], b.events[n]],
    }
  })
  return { checkpoints, preview: preview.name, png: png(preview.panels, 1, 720).toString('base64') }
}
