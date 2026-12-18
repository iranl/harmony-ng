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
