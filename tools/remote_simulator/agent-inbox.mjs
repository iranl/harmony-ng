#!/usr/bin/env node
// Rapid screen-to-agent submission inbox (zero external dependencies).
// CLI:
//   node agent-inbox.mjs [--pending] [--latest] [--json] [--ack <id|all>] [--clear] [--watch [--timeout-ms N]]
import fs from 'node:fs'
import { join } from 'node:path'
import { pathToFileURL } from 'node:url'
import { captureBookmark } from './bookmarks.mjs'
import { png, sha } from './frame.mjs'
import { blit565, drawText565, fillRect565, rgb565, strokeRect565, upscaleInt565 } from './bitmap-font.mjs'

export const DEFAULT_INBOX_DIR =
  process.env.HNG_SIM_INBOX || join(import.meta.dirname, 'builds', 'agent_inbox')

function ensureDir(dir) {
  fs.mkdirSync(dir, { recursive: true })
  return dir
}

function queuePath(dir) {
  return join(dir, 'queue.jsonl')
}

function readQueue(dir) {
  const qp = queuePath(dir)
  if (!fs.existsSync(qp)) return []
  return fs
    .readFileSync(qp, 'utf8')
    .split(/\r?\n/)
    .filter(Boolean)
    .map((line) => {
      try {
        return JSON.parse(line)
      } catch {
        return null
      }
    })
    .filter(Boolean)
}

function writeQueue(dir, items) {
  ensureDir(dir)
  const body = items.length ? items.map((x) => JSON.stringify(x)).join('\n') + '\n' : ''
  fs.writeFileSync(queuePath(dir), body)
}

function nextId(items) {
  let max = 0
  for (const it of items) {
    const m = /^shot-(\d+)$/.exec(it.id ?? '')
    if (m) max = Math.max(max, Number(m[1]))
  }
  return 'shot-' + String(max + 1).padStart(3, '0')
}

function clampSelection(sel) {
  if (!sel || typeof sel !== 'object') return null
  const x = Math.max(0, Math.min(239, Number(sel.x) | 0))
  const y = Math.max(0, Math.min(319, Number(sel.y) | 0))
  const w = Math.max(1, Math.min(240 - x, Number(sel.w ?? 1) | 0))
  const h = Math.max(1, Math.min(320 - y, Number(sel.h ?? 1) | 0))
  return { x, y, w, h }
}

function writeAtomic(path, data) {
  const tmp = path + '.tmp-' + process.pid
  fs.writeFileSync(tmp, data)
  fs.renameSync(tmp, path)
}

function renderAnnotatedPng(raw240, { state, selection, regions, includeOverlay }) {
  const up = upscaleInt565(raw240, 240, 320, 2) // 480x640
  const hdrH = 24
  const w = 480
  const h = 640 + hdrH
  const canvas = Buffer.alloc(w * h * 2)
  fillRect565(canvas, w, h, 0, 0, w, hdrH, rgb565(14, 22, 31))
  const pinTxt = selection ? ` PIN (${selection.x},${selection.y} ${selection.w}x${selection.h})` : ''
  drawText565(
    canvas,
    w,
    h,
    8,
    8,
    `${state.build_id} | ${state.model.slice(0, 3)} | ${state.view} | ${state.theme ?? ''}${pinTxt}`,
    rgb565(133, 224, 206),
    1,
    w - 16,
  )
  blit565(canvas, w, h, up, 480, 640, 0, hdrH)

  if (includeOverlay && Array.isArray(regions)) {
    const col = rgb565(116, 192, 252)
    for (const r of regions) {
      strokeRect565(canvas, w, h, r.x * 2, hdrH + r.y * 2, r.w * 2, r.h * 2, col)
    }
  }
  if (selection) {
    const hi = rgb565(255, 183, 3)
    const sx = selection.x * 2
    const sy = hdrH + selection.y * 2
    const sw = selection.w * 2
    const sh = selection.h * 2
    strokeRect565(canvas, w, h, sx, sy, sw, sh, hi)
    strokeRect565(canvas, w, h, sx + 1, sy + 1, Math.max(1, sw - 2), Math.max(1, sh - 2), hi)
    const t = Math.min(10, Math.floor(Math.min(sw, sh) / 2))
    const outer = rgb565(255, 42, 109)
    fillRect565(canvas, w, h, sx - 2, sy - 2, t + 2, 2, outer)
    fillRect565(canvas, w, h, sx - 2, sy - 2, 2, t + 2, outer)
    fillRect565(canvas, w, h, sx + sw - t, sy - 2, t + 2, 2, outer)
    fillRect565(canvas, w, h, sx + sw, sy - 2, 2, t + 2, outer)
    fillRect565(canvas, w, h, sx - 2, sy + sh, t + 2, 2, outer)
    fillRect565(canvas, w, h, sx - 2, sy + sh - t, 2, t + 2, outer)
    fillRect565(canvas, w, h, sx + sw - t, sy + sh, t + 2, 2, outer)
    fillRect565(canvas, w, h, sx + sw, sy + sh - t, 2, t + 2, outer)
  }
  return png(canvas, 1, w, h)
}

export function submitScreenToAgent(
  home,
  { note = '', selection = null, includeOverlay = false, inboxDir = DEFAULT_INBOX_DIR } = {},
) {
  ensureDir(inboxDir)
  const items = readQueue(inboxDir)
  const id = nextId(items)
  const raw = home.f.raw()
  const state = home.state()
  const bookmark = captureBookmark(home, `Inbox ${id}`)
  const sel = clampSelection(selection)
  const qx = sel ? Math.round(sel.x + sel.w / 2) : -1
  const qy = sel ? Math.round(sel.y + sel.h / 2) : -1
  const probe = home.probe ? home.probe(qx, qy) : { regions: [] }

  const nativePng = png(raw, 1, 240, 320)
  const scaledPng = png(upscaleInt565(raw, 240, 320, 2), 1, 480, 640)
  const nativePath = join(inboxDir, `${id}-native.png`)
  const scaledPath = join(inboxDir, `${id}.png`)
  fs.writeFileSync(nativePath, nativePng)
  fs.writeFileSync(scaledPath, scaledPng)

  let primaryPath = scaledPath
  let primaryBuf = scaledPng
  let annotatedPath = null
  if (sel || includeOverlay) {
    annotatedPath = join(inboxDir, `${id}-annotated.png`)
    const annBuf = renderAnnotatedPng(raw, {
      state,
      selection: sel,
      regions: probe.regions ?? [],
      includeOverlay,
    })
    fs.writeFileSync(annotatedPath, annBuf)
    primaryPath = annotatedPath
    primaryBuf = annBuf
  }

  const latestPng = join(inboxDir, 'latest.png')
  writeAtomic(latestPng, primaryBuf)

  const hits = sel
    ? (probe.regions ?? []).filter(
        (r) => r.x < sel.x + sel.w && r.x + r.w > sel.x && r.y < sel.y + sel.h && r.y + r.h > sel.y,
      )
    : []
  let pointInfo = null
  if (sel) {
    const px = raw.readUInt16LE((qy * 240 + qx) * 2)
    const r8 = ((px >> 11) << 3) | (px >> 13)
    const g8 = (((px >> 5) & 63) << 2) | ((px >> 9) & 3)
    const b8 = ((px & 31) << 3) | ((px & 31) >> 2)
    pointInfo = {
      x: qx,
      y: qy,
      rgb565: '0x' + px.toString(16).padStart(4, '0').toUpperCase(),
      hex: '#' + [r8, g8, b8].map((v) => v.toString(16).padStart(2, '0')).join('').toUpperCase(),
    }
  }

  const cleanNote = String(note ?? '').trim().slice(0, 500)
  const pinInline = sel ? ` pin=(${sel.x},${sel.y} ${sel.w}x${sel.h})` : ''
  const prompt_snippet = `@${primaryPath} [${id}] ${state.build_id} ${state.model}/${state.fixture} theme=${state.theme ?? ''} view=${state.view} act=${state.activity || 'none'}${pinInline}${cleanNote ? ' — ' + cleanNote : ''}`

  const record = {
    id,
    status: 'pending',
    created_at: new Date().toISOString(),
    note: cleanNote,
    build_id: state.build_id,
    model: state.model,
    fixture: state.fixture,
    theme: state.theme ?? null,
    font: state.options?.font ?? null,
    layout: state.options?.layout ?? null,
    view: state.view,
    activity: state.activity,
    device: state.device,
    scroll_px: state.scroll_px,
    raw_sha256: sha(raw),
    selection: sel,
    point: pointInfo,
    overlapping_targets: hits.map((h) => ({
      kind: h.kind,
      index: h.index,
      label: h.label,
      dispatch: h.dispatch,
      rect: { x: h.x, y: h.y, w: h.w, h: h.h },
    })),
    primary_png: primaryPath,
    native_png: nativePath,
    scaled_png: scaledPath,
    annotated_png: annotatedPath,
    latest_png: latestPng,
    prompt_snippet,
    bookmark,
  }

  fs.writeFileSync(join(inboxDir, `${id}.json`), JSON.stringify(record, null, 2))
  items.push(record)
  writeQueue(inboxDir, items)

  const latestMd = join(inboxDir, 'latest.md')
  const md = [
    `# Simulator Screen Submission — \`${id}\``,
    ``,
    `- **Status:** \`${record.status}\` · **Created:** \`${record.created_at}\``,
    `- **Note:** ${cleanNote || '_(none)_'}`,
    `- **Primary PNG:** \`${primaryPath}\``,
    `- **Native 240×320 PNG:** \`${nativePath}\``,
    `- **Stable Latest PNG:** \`${latestPng}\``,
    `- **Raw RGB565 SHA-256:** \`${record.raw_sha256}\``,
    ``,
    `## Session State`,
    `- Build: \`${record.build_id}\` · Model: \`${record.model}\` · Fixture: \`${record.fixture}\``,
    `- Theme/Font/Layout: \`${record.theme}/${record.font}/${record.layout}\``,
    `- View: \`${record.view}\` · Activity: \`${record.activity || 'none'}\` · Device: \`${record.device}\` · Scroll: \`${record.scroll_px} px\``,
    ...(sel
      ? [
          ``,
          `## Pinned Region`,
          `- Rect: \`(${sel.x}, ${sel.y}) ${sel.w}×${sel.h}\` · Center RGB565: \`${pointInfo.rgb565} (${pointInfo.hex})\``,
          ...(hits.length
            ? hits.map((h) => `- Target: \`${h.kind}#${h.index}\` "${h.label}" → \`${h.dispatch}\` \`[${h.x},${h.y} ${h.w}×${h.h}]\``)
            : [`- Target: _(dead zone / none)_`]),
        ]
      : []),
    ``,
    `## Prompt Snippet`,
    `\`\`\`text`,
    prompt_snippet,
    `\`\`\``,
    ``,
    `## Reproducible BookmarkV1`,
    `\`\`\`json`,
    JSON.stringify(bookmark, null, 2),
    `\`\`\``,
  ].join('\n')
  writeAtomic(latestMd, md + '\n')

  return {
    id,
    status: 'pending',
    primary_png: primaryPath,
    latest_png: latestPng,
    latest_md: latestMd,
    prompt_snippet,
    annotated_b64_png: primaryBuf.toString('base64'),
    record,
  }
}

export function listAgentInbox({ inboxDir = DEFAULT_INBOX_DIR, pendingOnly = false } = {}) {
  const items = readQueue(inboxDir)
  return pendingOnly ? items.filter((i) => i.status === 'pending') : items
}

export function ackAgentInbox({ inboxDir = DEFAULT_INBOX_DIR, id = 'all' } = {}) {
  const items = readQueue(inboxDir)
  let acked = 0
  for (const it of items) {
    if (it.status === 'pending' && (id === 'all' || it.id === id)) {
      it.status = 'acknowledged'
      it.acked_at = new Date().toISOString()
      acked++
    }
  }
  if (acked > 0) writeQueue(inboxDir, items)
  return { acked, pending: items.filter((i) => i.status === 'pending').length }
}

export function clearAgentInbox({ inboxDir = DEFAULT_INBOX_DIR } = {}) {
  writeQueue(inboxDir, [])
  return { cleared: true, pending: 0 }
}

if (import.meta.url === pathToFileURL(process.argv[1]).href) {
  const argv = process.argv.slice(2)
  let inboxDir = DEFAULT_INBOX_DIR
  let mode = 'pending'
  let asJson = false
  let ackId = 'all'
  let timeoutMs = 60000
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === '--dir' && argv[i + 1]) inboxDir = argv[++i]
    else if (argv[i] === '--latest') mode = 'latest'
    else if (argv[i] === '--pending') mode = 'pending'
    else if (argv[i] === '--all') mode = 'all'
    else if (argv[i] === '--json') asJson = true
    else if (argv[i] === '--clear') mode = 'clear'
    else if (argv[i] === '--watch') mode = 'watch'
    else if (argv[i] === '--timeout-ms' && argv[i + 1]) timeoutMs = Number(argv[++i]) || 60000
    else if (argv[i] === '--ack') {
      mode = 'ack'
      if (argv[i + 1] && !argv[i + 1].startsWith('-')) ackId = argv[++i]
    }
  }

  if (mode === 'clear') {
    console.log(JSON.stringify(clearAgentInbox({ inboxDir }), null, 2))
  } else if (mode === 'ack') {
    console.log(JSON.stringify(ackAgentInbox({ inboxDir, id: ackId }), null, 2))
  } else if (mode === 'latest') {
    const items = listAgentInbox({ inboxDir })
    const last = items.at(-1)
    if (!last) {
      console.log(asJson ? 'null' : '(agent inbox empty)')
      process.exit(0)
    }
    if (asJson) console.log(JSON.stringify(last, null, 2))
    else {
      const mdPath = join(inboxDir, 'latest.md')
      console.log(fs.existsSync(mdPath) ? fs.readFileSync(mdPath, 'utf8') : last.prompt_snippet)
    }
  } else if (mode === 'watch') {
    const baseline = new Set(listAgentInbox({ inboxDir }).map((i) => i.id))
    const deadline = Date.now() + timeoutMs
    await new Promise((resolve, reject) => {
      const iv = setInterval(() => {
        const fresh = listAgentInbox({ inboxDir, pendingOnly: true }).find((i) => !baseline.has(i.id))
        if (fresh) {
          clearInterval(iv)
          console.log(asJson ? JSON.stringify(fresh, null, 2) : fresh.prompt_snippet)
          resolve()
        } else if (Date.now() >= deadline) {
          clearInterval(iv)
          reject(Error('watch timeout'))
        }
      }, 150)
    })
  } else {
    const items = listAgentInbox({ inboxDir, pendingOnly: mode === 'pending' })
    if (asJson) console.log(JSON.stringify(items, null, 2))
    else if (!items.length) console.log('(no ' + (mode === 'pending' ? 'pending ' : '') + 'submissions)')
    else for (const it of items) console.log(it.prompt_snippet)
  }
}
