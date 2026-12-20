#!/usr/bin/env node
// High-speed firmware UI iteration loop:
//   node iterate.mjs [build_id] [--out <OUT_DIR>] [--no-hotswap] [--attach <INSTANCE_UUID>]
import fs from 'node:fs'
import net from 'node:net'
import { execFileSync } from 'node:child_process'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import { createInterface } from 'node:readline'
import { Runtime } from './runtime.mjs'
import { catalog, refreshCatalog } from './firmware.mjs'
import { sha, png } from './frame.mjs'

const here = import.meta.dirname
const buildsDir = join(here, 'builds')
const argv = process.argv.slice(2)
let buildId = null
let attachOverride = null
let outBase = process.env.HNG_SIM_OUT || join(tmpdir(), 'hng-sim-loop')
let doHotSwap = true

for (let i = 0; i < argv.length; i++) {
  if (argv[i] === '--out' && argv[i + 1]) outBase = argv[++i]
  else if (argv[i] === '--attach' && argv[i + 1]) attachOverride = argv[++i]
  else if (argv[i] === '--no-hotswap') doHotSwap = false
  else if (!argv[i].startsWith('-') && !buildId) buildId = argv[i]
}

function nextBuildId() {
  let max = 0
  if (fs.existsSync(buildsDir)) {
    for (const name of fs.readdirSync(buildsDir)) {
      const m = /^ui-(\d+)$/.exec(name)
      if (m) max = Math.max(max, Number(m[1]))
    }
  }
  return 'ui-' + String(max + 1).padStart(2, '0')
}

function prevOutDir(current) {
  if (!fs.existsSync(outBase)) return null
  const dirs = fs
    .readdirSync(outBase, { withFileTypes: true })
    .filter((d) => d.isDirectory() && d.name !== current && fs.existsSync(join(outBase, d.name, 'report.json')))
    .map((d) => ({ name: d.name, mtime: fs.statSync(join(outBase, d.name, 'report.json')).mtimeMs }))
    .sort((a, b) => b.mtime - a.mtime)
  return dirs[0]?.name ?? null
}

function upscale2x(raw) {
  const out = Buffer.alloc(480 * 640 * 2)
  for (let y = 0; y < 320; y++) {
    const sy = y * 480
    const dy0 = y * 2 * 960
    const dy1 = dy0 + 960
    for (let x = 0; x < 240; x++) {
      const px = raw.readUInt16LE(sy + x * 2)
      out.writeUInt16LE(px, dy0 + x * 4)
      out.writeUInt16LE(px, dy0 + x * 4 + 2)
      out.writeUInt16LE(px, dy1 + x * 4)
      out.writeUInt16LE(px, dy1 + x * 4 + 2)
    }
  }
  return out
}

function countDiffPixels(a, b) {
  let n = 0
  for (let i = 0; i < a.length; i += 2) {
    if (a.readUInt16LE(i) !== b.readUInt16LE(i)) n++
  }
  return n
}

function makeContactSheet(frames, cols = 3) {
  const gap = 8
  const rows = Math.ceil(frames.length / cols)
  const w = cols * 240 + (cols + 1) * gap
  const h = rows * 320 + (rows + 1) * gap
  const out = Buffer.alloc(w * h * 2)
  for (let i = 0; i < out.length; i += 2) out.writeUInt16LE(0x10a2, i)
  frames.forEach((raw, idx) => {
    const col = idx % cols
    const row = Math.floor(idx / cols)
    const ox = gap + col * (240 + gap)
    const oy = gap + row * (320 + gap)
    for (let y = 0; y < 320; y++) {
      raw.copy(out, ((oy + y) * w + ox) * 2, y * 480, (y + 1) * 480)
    }
  })
  return { buffer: out, width: w, height: h }
}

const pipePath = (instance) =>
  process.platform === 'win32' ? '\\\\.\\pipe\\hng-sim-' + instance : join(tmpdir(), 'hng-sim-' + instance + '.sock')

async function hotSwapServer(id) {
  let instance = attachOverride
  if (!instance) {
    const infoPath = join(buildsDir, 'server.json')
    if (!fs.existsSync(infoPath)) return { swapped: 0, reason: 'no server.json', sessions: [] }
    const info = JSON.parse(fs.readFileSync(infoPath, 'utf8'))
    instance = info.instance
  }
  return await new Promise((resolve) => {
    const sock = net.connect(pipePath(instance))
    const timeout = setTimeout(() => {
      sock.destroy()
      resolve({ swapped: 0, reason: 'pipe timeout', sessions: [] })
    }, 15000)
    sock.on('error', (err) => {
      clearTimeout(timeout)
      resolve({ swapped: 0, reason: err.code || err.message, sessions: [] })
    })
    sock.on('connect', async () => {
      const iter = createInterface({ input: sock })[Symbol.asyncIterator]()
      const rpc = async (op, args = {}) => {
        sock.write(JSON.stringify({ op, args }) + '\n')
        const line = await iter.next()
        if (line.done) throw Error('socket closed')
        return JSON.parse(line.value)
      }
      try {
        const list = await rpc('hng_sim_sessions')
        const restored = []
        for (const s of list.sessions ?? []) {
          const saved = {
            session_id: s.session_id,
            fixture: s.fixture ?? 'five',
            model: s.model ?? 'Elite',
            clock_mode: s.clock_mode ?? 'manual',
            activity: s.activity ?? '',
            view: s.view ?? 'activities',
            options: { ...(s.options ?? {}), theme: s.theme || s.options?.theme || 'dark' },
          }
          await rpc('hng_sim_reset', {
            session_id: saved.session_id,
            build_id: id,
            fixture: saved.fixture,
            options: saved.options,
          })
          await rpc('hng_sim_inject', { session_id: saved.session_id, change: { clock_mode: 'manual' } })
          if (saved.activity && saved.activity !== '-1') {
            const actIdx =
              saved.fixture === 'theatre'
                ? saved.activity === '9'
                  ? 1
                  : saved.activity === '4'
                    ? 2
                    : 0
                : Math.max(0, (Number(saved.activity) || 1) - 1)
            const y = 64 + actIdx * 54
            await rpc('hng_sim_input', { session_id: saved.session_id, events: { type: 'tap', x: 120, y } })
            const st = await rpc('hng_sim_state', { session_id: saved.session_id })
            if (st.confirm === actIdx) {
              await rpc('hng_sim_input', { session_id: saved.session_id, events: { type: 'tap', x: 120, y } })
            }
            await rpc('hng_sim_advance', { session_id: saved.session_id, until: 'idle', budget_ms: 2500 })
          }
          if (saved.view === 'devices') {
            const devKey = saved.model === 'Elite' ? 'Devices' : 'Home'
            await rpc('hng_sim_input', { session_id: saved.session_id, events: { type: 'key', key: devKey } })
            await rpc('hng_sim_advance', { session_id: saved.session_id, until: 'idle', budget_ms: 1200 })
          } else if (saved.view === 'numpad' || saved.view === 'favorites') {
            for (let i = 0; i < 3; i++) {
              const st = await rpc('hng_sim_state', { session_id: saved.session_id })
              if (st.view === saved.view) break
              await rpc('hng_sim_input', {
                session_id: saved.session_id,
                events: { type: 'swipe', x: 196, y: 160, to_x: 44, to_y: 160, duration_ms: 128 },
              })
              await rpc('hng_sim_advance', { session_id: saved.session_id, until: 'idle', budget_ms: 1000 })
            }
          }
          await rpc('hng_sim_inject', { session_id: saved.session_id, change: { clock_mode: saved.clock_mode } })
          const after = await rpc('hng_sim_state', { session_id: saved.session_id })
          restored.push({
            session_id: saved.session_id,
            view: after.view,
            activity: after.activity,
            theme: after.theme,
          })
        }
        clearTimeout(timeout)
        sock.end()
        resolve({ swapped: restored.length, sessions: restored })
      } catch (e) {
        clearTimeout(timeout)
        sock.destroy()
        resolve({ swapped: 0, reason: e.message, sessions: [] })
      }
    })
  })
}

buildId = buildId ?? nextBuildId()
const outDir = join(outBase, buildId)
fs.mkdirSync(outDir, { recursive: true })

const t0 = Date.now()
let reusedBuild = false
if (!fs.existsSync(join(buildsDir, buildId, 'manifest.json'))) {
  console.log(`[iterate] Building ${buildId}...`)
  execFileSync(process.execPath, [join(here, 'build.mjs'), join(here, '../..'), buildId], {
    stdio: 'inherit',
  })
} else {
  reusedBuild = true
  console.log(`[iterate] Build ${buildId} already exists; reusing immutable snapshot.`)
}
const buildMs = Date.now() - t0
refreshCatalog()

const rt = new Runtime()
const cases = [
  ['01_theatre_light_large_hero', 'Ultimate', { theme: 'light', font: 'large' }, 0],
  ['02_theatre_dark_hero', 'Elite', { theme: 'dark', font: 'normal' }, 0],
  ['03_theatre_dark_4devs_xlarge', 'Elite', { theme: 'dark', font: 'xlarge' }, 1],
  ['04_theatre_classic_hero', 'Elite', { theme: 'classic', font: 'normal' }, 0],
  ['05_theatre_colourful_hero', 'Ultimate', { theme: 'colourful', font: 'normal' }, 0],
  ['06_controls_grid_light', 'Ultimate', { theme: 'light', font: 'large' }, 2],
  ['07_controls_grid_dark', 'Elite', { theme: 'dark', font: 'normal' }, 2],
  ['08_activities_home_light', 'Ultimate', { theme: 'light', font: 'large' }, null],
]

// Matches device_rows_y() in payload/source/remote/remote_ui_activity.c (HERO_ROW_H = 30, bottom = 306).
const HERO_3DEV_ROWS = [
  [0, 'BenQ Projector', 223],
  [1, 'Apple TV (network)', 253],
  [2, 'Receiver', 283],
]

const prevId = prevOutDir(buildId)
const results = []
const rawFrames = []
const hitTests = []
let raw09 = null
let diffPx09 = null

for (const [name, model, opts, actIdx] of cases) {
  const s = await rt.run('iter', 'start', {
    build_id: buildId,
    model,
    fixture: 'theatre',
    seed: 20261219,
    clock_mode: 'manual',
    options: { layout: 'list', confirm: false, ...opts },
  })
  if (s.error) throw Error(`start failed: ${s.error}`)
  const sid = s.session_id
  if (actIdx !== null) {
    const y = 64 + actIdx * 54
    await rt.run('iter', 'input', { session_id: sid, events: { type: 'tap', x: 120, y } })
    await rt.run('iter', 'advance', { session_id: sid, until: 'idle', budget_ms: 2500 })
  }
  const home = rt.homes.get(sid)
  const raw = home.f.raw()
  fs.writeFileSync(join(outDir, name + '.png'), png(upscale2x(raw), 1, 480, 640))
  fs.writeFileSync(join(outDir, name + '.rgb565'), raw)
  let diffPx = null
  if (prevId && fs.existsSync(join(outBase, prevId, name + '.rgb565'))) {
    diffPx = countDiffPixels(fs.readFileSync(join(outBase, prevId, name + '.rgb565')), raw)
  }
  rawFrames.push(raw)
  results.push({ name, model, theme: opts.theme, font: opts.font, raw_sha256: sha(raw), diff_vs_prev: diffPx })

  if (name === '01_theatre_light_large_hero') {
    for (const [devIdx, devName, y] of HERO_3DEV_ROWS) {
      await rt.run('iter', 'input', { session_id: sid, events: { type: 'tap', x: 120, y } })
      const browsed = await rt.run('iter', 'advance', { session_id: sid, until: 'idle', budget_ms: 800 })
      const pass = browsed.view === 'devices' && browsed.device === devIdx
      hitTests.push({ screen: name, devIdx, devName, y, view: browsed.view, device: browsed.device, pass })
      if (devIdx === 1 && pass) {
        raw09 = home.f.raw()
        fs.writeFileSync(join(outDir, '09_device_browser_light.png'), png(upscale2x(raw09), 1, 480, 640))
        fs.writeFileSync(join(outDir, '09_device_browser_light.rgb565'), raw09)
        if (prevId && fs.existsSync(join(outBase, prevId, '09_device_browser_light.rgb565'))) {
          diffPx09 = countDiffPixels(
            fs.readFileSync(join(outBase, prevId, '09_device_browser_light.rgb565')),
            raw09,
          )
        }
      }
      await rt.run('iter', 'input', { session_id: sid, events: { type: 'key', key: 'Back' } })
      await rt.run('iter', 'advance', { session_id: sid, until: 'idle', budget_ms: 800 })
    }
  }
  await rt.run('iter', 'close', { session_id: sid })
}

if (raw09) {
  rawFrames.push(raw09)
  results.push({
    name: '09_device_browser_light',
    model: 'Ultimate',
    theme: 'light',
    font: 'large',
    raw_sha256: sha(raw09),
    diff_vs_prev: diffPx09,
  })
}

const sheet = makeContactSheet(rawFrames)
fs.writeFileSync(join(outDir, 'contact_sheet.png'), png(sheet.buffer, 1, sheet.width, sheet.height))

const failedHits = hitTests.filter((h) => !h.pass)
let hotSwap = null
if (doHotSwap) hotSwap = await hotSwapServer(buildId)

const report = {
  build_id: buildId,
  reused_build: reusedBuild,
  prev_build: prevId,
  build_ms: buildMs,
  out_dir: outDir,
  contact_sheet: join(outDir, 'contact_sheet.png'),
  hit_tests_passed: failedHits.length === 0,
  hit_tests: hitTests,
  hot_swap: hotSwap,
  screens: results,
}
fs.writeFileSync(join(outDir, 'report.json'), JSON.stringify(report, null, 2))
console.log(
  JSON.stringify(
    {
      build_id: buildId,
      build_ms: buildMs,
      prev_build: prevId,
      hit_tests_passed: report.hit_tests_passed,
      hot_swap: hotSwap,
      out_dir: outDir,
    },
    null,
    2,
  ),
)
if (failedHits.length > 0) {
  console.error('HIT TEST FAILURES:', failedHits)
  process.exit(1)
}
