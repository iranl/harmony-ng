// Deterministic transition frame capture and timestamped contact strip PNG.
// CLI: node transitions.mjs [build_id] [action] [--route hero] [--theme dark] [--out <DIR>]
import fs from 'node:fs'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import { pathToFileURL } from 'node:url'
import { Runtime } from './runtime.mjs'
import { applyBookmark, STARTER_BOOKMARKS } from './bookmarks.mjs'
import { png, sha } from './frame.mjs'
import { blit565, drawText565, fillRect565, rgb565, strokeRect565 } from './bitmap-font.mjs'

export const TRANSITION_ACTIONS = [
  'swipe_left',
  'swipe_right',
  'open_device',
  'back',
  'open_menu',
  'switch_activity',
  'sleep_fade',
]

function diffCount(a, b) {
  let n = 0
  for (let i = 0; i < a.length; i += 2) if (a.readUInt16LE(i) !== b.readUInt16LE(i)) n++
  return n
}

function visibleRaw(raw, light) {
  if (light >= 0.999) return Buffer.from(raw)
  const out = Buffer.alloc(raw.length)
  for (let i = 0; i < raw.length; i += 2) {
    const p = raw.readUInt16LE(i)
    const r = Math.round((((p >> 11) << 3) | (p >> 13)) * light)
    const g = Math.round(((((p >> 5) & 63) << 2) | ((p >> 9) & 3)) * light)
    const b = Math.round((((p & 31) << 3) | ((p & 31) >> 2)) * light)
    out.writeUInt16LE(rgb565(r, g, b), i)
  }
  return out
}

function detectTransientGhosts(frames) {
  if (frames.length < 3) return frames.map(() => ({ count: 0, rect: null }))
  const first = frames[0].raw
  const last = frames[frames.length - 1].raw
  return frames.map((f, idx) => {
    if (idx === 0 || idx === frames.length - 1) return { count: 0, rect: null }
    let count = 0,
      x0 = 240,
      y0 = 320,
      x1 = -1,
      y1 = -1
    const prev = frames[idx - 1].raw
    const next = frames[idx + 1].raw
    for (let y = 0; y < 320; y++) {
      const rowOff = y * 480
      for (let x = 0; x < 240; x++) {
        const i = rowOff + x * 2
        const c = f.raw.readUInt16LE(i)
        const s = first.readUInt16LE(i)
        const e = last.readUInt16LE(i)
        const singleFrameFlash =
          c !== prev.readUInt16LE(i) && c !== next.readUInt16LE(i) && prev.readUInt16LE(i) === next.readUInt16LE(i)
        const staticHeaderTear = y < 24 && (x < 42 || x >= 188) && s === e && c !== s
        if (singleFrameFlash || staticHeaderTear) {
          count++
          if (x < x0) x0 = x
          if (x > x1) x1 = x
          if (y < y0) y0 = y
          if (y > y1) y1 = y
        }
      }
    }
    return { count, rect: count ? { x: x0, y: y0, w: x1 - x0 + 1, h: y1 - y0 + 1 } : null }
  })
}

export async function captureTransitionStrip(runtime, rawBookmark, actionName, { buildId, maxFrames = 24 } = {}) {
  if (!TRANSITION_ACTIONS.includes(actionName)) throw Error('unknown_transition_action')
  const { state: startState, bookmark } = await applyBookmark(runtime, 'trans', null, rawBookmark, buildId)
  const sid = startState.session_id
  const home = runtime.homes.get(sid)
  home.config.clock_mode = 'manual'
  try {
    const startMs = home.ms
    const frames = []
    const pushFrame = () => {
      const raw = home.f.raw()
      const s = home.f.read()
      const prev = frames.at(-1)
      const ch = prev ? diffCount(prev.raw, raw) : 0
      frames.push({
        index: frames.length,
        rel_ms: home.ms - startMs,
        frame_serial: s.frame,
        light: Number(home.light.toFixed(3)),
        transition: s.transition,
        changed_vs_prev: ch,
        duplicate_of_prev: prev ? ch === 0 && home.light === prev.light : false,
        raw_sha256: sha(raw),
        raw: visibleRaw(raw, home.light),
      })
    }

    pushFrame()

    if (actionName === 'swipe_left') {
      home.input({ type: 'swipe', x: 196, y: 160, to_x: 44, to_y: 160, duration_ms: 128 }, 'trans')
    } else if (actionName === 'swipe_right') {
      home.input({ type: 'swipe', x: 44, y: 160, to_x: 196, to_y: 160, duration_ms: 128 }, 'trans')
    } else if (actionName === 'open_device') {
      const p = home.probe()
      const row = p.regions.find((r) => r.kind === 'hero_device' || r.kind === 'device_row')
      if (row) home.input({ type: 'tap', x: Math.round(row.x + row.w / 2), y: Math.round(row.y + row.h / 2) }, 'trans')
    } else if (actionName === 'back') {
      home.input({ type: 'key', key: 'Back' }, 'trans')
    } else if (actionName === 'open_menu') {
      const p = home.probe()
      const gear = p.regions.find((r) => r.kind === 'header' && r.dispatch === 'open_menu')
      if (gear) home.input({ type: 'tap', x: Math.round(gear.x + gear.w / 2), y: Math.round(gear.y + gear.h / 2) }, 'trans')
      else {
        const k = home.config.model === 'Elite' ? 'Activities' : 'Star'
        home.input({ type: 'key_down', key: k }, 'trans')
        home.advance({ ms: 900 })
        home.input({ type: 'key_up', key: k }, 'trans')
      }
    } else if (actionName === 'switch_activity') {
      const p = home.probe()
      const act = p.regions.find((r) => r.kind === 'activity')
      if (act) {
        const pt = { x: Math.round(act.x + act.w / 2), y: Math.round(act.y + act.h / 2) }
        home.input({ type: 'tap', ...pt }, 'trans')
        if (home.f.read().confirm === act.index) home.input({ type: 'tap', ...pt }, 'trans')
      }
    } else if (actionName === 'sleep_fade') {
      const idleLeft = Math.max(0, home.config.options.idle_ms - (home.ms - home.last))
      home.advance({ ms: idleLeft })
    }

    pushFrame()
    for (let i = 0; i < maxFrames - 2; i++) {
      const s = home.f.read()
      const done = actionName === 'sleep_fade' ? home.light <= 0 : !s.transition && !s.scrolling && !s.switching && !s.dirty
      if (done && i > 0) break
      home.advance({ frames: 1 })
      pushFrame()
    }

    const ghosts = detectTransientGhosts(frames)
    let totalGhost = 0
    for (let i = 0; i < frames.length; i++) {
      frames[i].transient_ghost_pixels = ghosts[i].count
      frames[i].ghost_rect = ghosts[i].rect
      totalGhost += ghosts[i].count
    }

    const cols = Math.min(6, frames.length)
    const rows = Math.ceil(frames.length / cols)
    const gap = 8
    const hdrH = 32
    const labelH = 22
    const w = cols * 240 + (cols + 1) * gap
    const h = hdrH + rows * (320 + labelH) + (rows + 1) * gap
    const bg = rgb565(17, 23, 30)
    const bar = rgb565(28, 39, 51)
    const text = rgb565(233, 239, 244)
    const accent = rgb565(133, 224, 206)
    const warn = rgb565(255, 183, 3)
    const canvas = Buffer.alloc(w * h * 2)
    fillRect565(canvas, w, h, 0, 0, w, h, bg)
    fillRect565(canvas, w, h, 0, 0, w, hdrH, bar)
    const totalMs = frames.at(-1)?.rel_ms ?? 0
    const title = `BUILD ${buildId ?? home.config.build_id} | ${actionName} | ${frames.length} FRAMES (${totalMs}ms) | GHOST ${totalGhost}px`
    drawText565(canvas, w, h, 10, 12, title, totalGhost > 0 ? warn : accent, 1)

    frames.forEach((f, idx) => {
      const col = idx % cols
      const row = Math.floor(idx / cols)
      const cx = gap + col * (240 + gap)
      const cy = hdrH + gap + row * (320 + labelH + gap)
      fillRect565(canvas, w, h, cx, cy, 240, labelH, bar)
      const dTxt = idx === 0 ? 'START' : f.duplicate_of_prev ? 'DUP' : `d${f.changed_vs_prev}`
      const gTxt = f.transient_ghost_pixels > 0 ? ` G:${f.transient_ghost_pixels}` : ''
      drawText565(
        canvas,
        w,
        h,
        cx + 6,
        cy + 7,
        `#${String(idx).padStart(2, '0')} +${f.rel_ms}ms ${dTxt}${gTxt}`,
        f.transient_ghost_pixels > 0 ? warn : text,
        1,
        228,
      )
      blit565(canvas, w, h, f.raw, 240, 320, cx, cy + labelH)
      strokeRect565(canvas, w, h, cx, cy + labelH, 240, 320, f.transient_ghost_pixels > 0 ? warn : rgb565(56, 70, 84))
    })

    const stripPng = png(canvas, 1, w, h)
    return {
      build_id: buildId ?? home.config.build_id,
      action: actionName,
      route: bookmark.route,
      width: w,
      height: h,
      frame_count: frames.length,
      duration_ms: totalMs,
      total_ghost_pixels: totalGhost,
      strip_sha256: sha(stripPng),
      png: stripPng.toString('base64'),
      frames: frames.map(({ raw, ...rest }) => rest),
    }
  } finally {
    await runtime.run('trans', 'close', { session_id: sid })
  }
}

if (import.meta.url === pathToFileURL(process.argv[1]).href) {
  const argv = process.argv.slice(2)
  const pos = []
  let outDir = join(tmpdir(), 'hng-sim-transitions')
  let route = 'hero'
  let theme = 'dark'
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === '--out' && argv[i + 1]) outDir = argv[++i]
    else if (argv[i] === '--route' && argv[i + 1]) route = argv[++i]
    else if (argv[i] === '--theme' && argv[i + 1]) theme = argv[++i]
    else if (!argv[i].startsWith('-')) pos.push(argv[i])
  }
  const buildId = pos[0] ?? 'm2'
  const action = pos[1] ?? 'swipe_left'
  fs.mkdirSync(outDir, { recursive: true })
  const rt = new Runtime()
  const base = { ...STARTER_BOOKMARKS[0], route, options: { ...STARTER_BOOKMARKS[0].options, theme } }
  const res = await captureTransitionStrip(rt, base, action, { buildId })
  const pngPath = join(outDir, `transition-${buildId}-${action}.png`)
  const jsonPath = join(outDir, `transition-${buildId}-${action}.json`)
  fs.writeFileSync(pngPath, Buffer.from(res.png, 'base64'))
  const { png: _, ...meta } = res
  fs.writeFileSync(jsonPath, JSON.stringify(meta, null, 2))
  console.log(
    JSON.stringify(
      {
        build_id: buildId,
        action,
        frames: res.frame_count,
        duration_ms: res.duration_ms,
        total_ghost_pixels: res.total_ghost_pixels,
        png: pngPath,
        json: jsonPath,
      },
      null,
      2,
    ),
  )
}
