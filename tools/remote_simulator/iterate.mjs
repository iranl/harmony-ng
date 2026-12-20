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
import { navigateToRoute } from './routes.mjs'
import { inferRoute } from './bookmarks.mjs'
import { runScreenChecks } from './checks.mjs'
import { renderLabelledSheet } from './matrix.mjs'
import { upscaleInt565 } from './bitmap-font.mjs'
import { listAgentInbox } from './agent-inbox.mjs'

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

function countDiffPixels(a, b) {
  let n = 0
  for (let i = 0; i < a.length; i += 2) {
    if (a.readUInt16LE(i) !== b.readUInt16LE(i)) n++
  }
  return n
}

const pipePath = (instance) =>
  process.platform === 'win32' ? '\\\\.\\pipe\\hng-sim-' + instance : join(tmpdir(), 'hng-sim-' + instance + '.sock')

async function restoreSessionOnPipe(rpc, s, newBuildId) {
  const saved = {
    session_id: s.session_id,
    fixture: s.fixture ?? 'five',
    model: s.model ?? 'Elite',
    clock_mode: s.clock_mode ?? 'manual',
    activity: s.activity ?? '',
    view: s.view ?? 'activities',
    device: s.device ?? -1,
    settings_page: s.settings_page ?? -1,
    scroll_px: s.scroll_px ?? 0,
    light: s.light ?? 1,
    options: { ...(s.options ?? {}), theme: s.theme || s.options?.theme || 'dark' },
  }
  const { route, route_arg } = inferRoute(saved)
  const actKey = saved.model === 'Elite' ? 'Activities' : 'Star'
  const devKey = saved.model === 'Elite' ? 'Devices' : 'Home'
  const sid = saved.session_id

  await rpc('hng_sim_reset', {
    session_id: sid,
    build_id: newBuildId,
    fixture: saved.fixture,
    options: { ...saved.options },
  })
  await rpc('hng_sim_inject', { session_id: sid, change: { clock_mode: 'manual' } })

  const startAct = async (idx) => {
    const y = 64 + idx * 54
    await rpc('hng_sim_input', { session_id: sid, events: { type: 'tap', x: 120, y } })
    const st = await rpc('hng_sim_state', { session_id: sid })
    if (st.confirm === idx) {
      await rpc('hng_sim_input', { session_id: sid, events: { type: 'tap', x: 120, y } })
    }
    return rpc('hng_sim_advance', { session_id: sid, until: 'idle', budget_ms: 2500 })
  }

  let actIdx = 0
  if (saved.fixture === 'theatre') actIdx = saved.activity === '9' ? 1 : saved.activity === '4' ? 2 : 0
  else {
    const n = Number(saved.activity)
    actIdx = Number.isInteger(n) && n >= 1 ? n - 1 : 0
  }

  if (saved.activity && saved.activity !== '-1') {
    await startAct(actIdx)
  }

  if (route === 'home') {
    const st = await rpc('hng_sim_state', { session_id: sid })
    if (st.view !== 'activities') {
      await rpc('hng_sim_input', { session_id: sid, events: { type: 'key', key: actKey } })
      await rpc('hng_sim_advance', { session_id: sid, until: 'idle', budget_ms: 1000 })
    }
  } else if (route === 'devices' || route === 'device_detail') {
    await rpc('hng_sim_input', { session_id: sid, events: { type: 'key', key: devKey } })
    await rpc('hng_sim_advance', { session_id: sid, until: 'idle', budget_ms: 1200 })
    if (route === 'device_detail' && Number.isInteger(route_arg) && route_arg >= 0) {
      const y = 61 + route_arg * 39
      await rpc('hng_sim_input', { session_id: sid, events: { type: 'tap', x: 120, y: Math.min(300, y) } })
      await rpc('hng_sim_advance', { session_id: sid, until: 'idle', budget_ms: 1000 })
    }
  } else if (route === 'numpad' || route === 'favorites') {
    for (let i = 0; i < 3; i++) {
      const st = await rpc('hng_sim_state', { session_id: sid })
      if (st.view === route) break
      await rpc('hng_sim_input', {
        session_id: sid,
        events: { type: 'swipe', x: 196, y: 160, to_x: 44, to_y: 160, duration_ms: 128 },
      })
      await rpc('hng_sim_advance', { session_id: sid, until: 'idle', budget_ms: 1000 })
    }
  } else if (route === 'menu' || route === 'settings' || route === 'theme_picker') {
    await rpc('hng_sim_input', { session_id: sid, events: { type: 'key_down', key: actKey } })
    await rpc('hng_sim_advance', { session_id: sid, ms: 1000 })
    await rpc('hng_sim_input', { session_id: sid, events: { type: 'key_up', key: actKey } })
    await rpc('hng_sim_advance', { session_id: sid, until: 'idle', budget_ms: 600 })
    if (route === 'settings' || route === 'theme_picker') {
      await rpc('hng_sim_input', { session_id: sid, events: [{ type: 'key', key: 'Down' }, { type: 'key', key: 'OK' }] })
      await rpc('hng_sim_advance', { session_id: sid, until: 'idle', budget_ms: 1000 })
    }
  }

  if (saved.scroll_px > 0) {
    for (let i = 0; i < 8; i++) {
      const st = await rpc('hng_sim_state', { session_id: sid })
      const delta = saved.scroll_px - st.scroll_px
      if (Math.abs(delta) <= 10) break
      const step = Math.max(-160, Math.min(160, delta))
      await rpc('hng_sim_input', {
        session_id: sid,
        events: { type: 'swipe', x: 120, y: 240, to_x: 120, to_y: Math.max(46, 240 - step), duration_ms: 280 },
      })
      await rpc('hng_sim_advance', { session_id: sid, until: 'idle', budget_ms: 1000 })
      const after = await rpc('hng_sim_state', { session_id: sid })
      if (after.scroll_px === st.scroll_px) break
    }
  }
  if (saved.light === 0) {
    await rpc('hng_sim_inject', { session_id: sid, change: { screen: false } })
  }
  await rpc('hng_sim_inject', { session_id: sid, change: { clock_mode: saved.clock_mode } })
  const finalState = await rpc('hng_sim_state', { session_id: sid })
  return {
    session_id: sid,
    route,
    preserved_view: finalState.view,
    preserved_activity: finalState.activity,
    preserved_device: finalState.device,
    preserved_theme: finalState.theme,
  }
}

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
          restored.push(await restoreSessionOnPipe(rpc, s, id))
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
const meta = catalog.get(buildId)?.meta
const installedThemes = meta?.themes ?? ['dark', 'light', 'classic']
const altTheme = installedThemes.includes('colourful') ? 'colourful' : installedThemes[0]

const rt = new Runtime()
const cases = [
  ['01_theatre_light_large_hero', 'Ultimate', { theme: 'light', font: 'large' }, 'hero', 0],
  ['02_theatre_dark_hero', 'Elite', { theme: 'dark', font: 'normal' }, 'hero', 0],
  ['03_theatre_dark_4devs_xlarge', 'Elite', { theme: 'dark', font: 'xlarge' }, 'hero', 1],
  ['04_theatre_classic_hero', 'Elite', { theme: 'classic', font: 'normal' }, 'hero', 0],
  ['05_theatre_' + altTheme + '_hero', 'Ultimate', { theme: altTheme, font: 'normal' }, 'hero', 0],
  ['06_controls_grid_light', 'Ultimate', { theme: 'light', font: 'large' }, 'grid', 2],
  ['07_controls_grid_dark', 'Elite', { theme: 'dark', font: 'normal' }, 'grid', 2],
  ['08_activities_home_light', 'Ultimate', { theme: 'light', font: 'large' }, 'home', null],
]

const prevId = prevOutDir(buildId)
const results = []
const sheetTiles = []
const hitTests = []
const allErrors = []
const allWarnings = []
let tile09 = null
let result09 = null

for (let idx = 0; idx < cases.length; idx++) {
  const [name, model, opts, route, arg] = cases[idx]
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
  const home = rt.homes.get(sid)
  await navigateToRoute(home, route, arg, 'iter')

  const raw = home.f.raw()
  fs.writeFileSync(join(outDir, name + '.png'), png(upscaleInt565(raw, 240, 320, 2), 1, 480, 640))
  fs.writeFileSync(join(outDir, name + '.rgb565'), raw)
  let diffPx = null
  if (prevId && fs.existsSync(join(outBase, prevId, name + '.rgb565'))) {
    diffPx = countDiffPixels(fs.readFileSync(join(outBase, prevId, name + '.rgb565')), raw)
  }

  const check = runScreenChecks(home, name, { verifyTaps: true })
  allErrors.push(...check.errors)
  allWarnings.push(...check.warnings)
  const badge = !check.passed ? 'FAIL' : diffPx === null ? 'NEW' : diffPx === 0 ? 'SAME' : `d${diffPx}`
  sheetTiles.push({
    label: `#${String(idx + 1).padStart(2, '0')} ${name.replace(/^\d+_/, '').slice(0, 28)}`,
    sublabel: `${model.slice(0, 3)} ${opts.theme}/${opts.font} err:${check.errors.length}`,
    badge,
    status: check.passed ? 'OK' : 'FAIL',
    raw,
  })
  results.push({
    name,
    model,
    theme: opts.theme,
    font: opts.font,
    raw_sha256: sha(raw),
    diff_vs_prev: diffPx,
    checks_passed: check.passed,
    verified_taps: check.verified_taps,
    errors: check.errors.length,
    warnings: check.warnings.length,
  })

  if (name === '01_theatre_light_large_hero') {
    const heroRows = home
      .probe()
      .regions.filter((r) => r.kind === 'hero_device')
      .sort((a, b) => a.index - b.index)
    for (const [devIdx, devName] of [
      [0, 'BenQ Projector'],
      [1, 'Apple TV (network)'],
      [2, 'Receiver'],
    ]) {
      const reg = heroRows.find((r) => r.index === devIdx)
      if (!reg) {
        hitTests.push({ screen: name, devIdx, devName, y: null, span: null, view: null, device: null, pass: false, reason: 'hero_device region missing' })
        continue
      }
      const cy = Math.round(reg.y + reg.h / 2)
      await rt.run('iter', 'input', { session_id: sid, events: { type: 'tap', x: Math.round(reg.x + reg.w / 2), y: cy } })
      const browsed = await rt.run('iter', 'advance', { session_id: sid, until: 'idle', budget_ms: 800 })
      const pass = browsed.view === 'devices' && browsed.device === devIdx
      hitTests.push({
        screen: name,
        devIdx,
        devName,
        y: cy,
        span: [reg.y, reg.y + reg.h - 1],
        view: browsed.view,
        device: browsed.device,
        pass,
      })
      if (devIdx === 1 && pass) {
        const raw09 = home.f.raw()
        fs.writeFileSync(join(outDir, '09_device_browser_light.png'), png(upscaleInt565(raw09, 240, 320, 2), 1, 480, 640))
        fs.writeFileSync(join(outDir, '09_device_browser_light.rgb565'), raw09)
        let diffPx09 = null
        if (prevId && fs.existsSync(join(outBase, prevId, '09_device_browser_light.rgb565'))) {
          diffPx09 = countDiffPixels(fs.readFileSync(join(outBase, prevId, '09_device_browser_light.rgb565')), raw09)
        }
        const check09 = runScreenChecks(home, '09_device_browser_light', { verifyTaps: true })
        allErrors.push(...check09.errors)
        allWarnings.push(...check09.warnings)
        tile09 = {
          label: '#09 device_browser_light',
          sublabel: `Ult light/large err:${check09.errors.length}`,
          badge: !check09.passed ? 'FAIL' : diffPx09 === null ? 'NEW' : diffPx09 === 0 ? 'SAME' : `d${diffPx09}`,
          status: check09.passed ? 'OK' : 'FAIL',
          raw: raw09,
        }
        result09 = {
          name: '09_device_browser_light',
          model: 'Ultimate',
          theme: 'light',
          font: 'large',
          raw_sha256: sha(raw09),
          diff_vs_prev: diffPx09,
          checks_passed: check09.passed,
          verified_taps: check09.verified_taps,
          errors: check09.errors.length,
          warnings: check09.warnings.length,
        }
      }
      await rt.run('iter', 'input', { session_id: sid, events: { type: 'key', key: 'Back' } })
      await rt.run('iter', 'advance', { session_id: sid, until: 'idle', budget_ms: 800 })
    }
  }
  await rt.run('iter', 'close', { session_id: sid })
}

if (tile09) {
  sheetTiles.push(tile09)
  results.push(result09)
}

const failedHits = hitTests.filter((h) => !h.pass)
const sheet = renderLabelledSheet(sheetTiles, {
  title: `BUILD ${buildId} | ${(meta?.commit ?? '').slice(0, 8)} (${meta?.mode ?? 'local'}) | ${sheetTiles.length} SCREENS | HITS ${hitTests.length - failedHits.length}/${hitTests.length}`,
  subtitle: `SRC ${(meta?.source ?? '').slice(0, 8)} | PREV ${prevId ?? 'none'} | ERRORS ${allErrors.length} | WARNINGS ${allWarnings.length}`,
  cols: 3,
  scale: 1,
})
const sheetPath = join(outDir, 'contact_sheet.png')
fs.writeFileSync(sheetPath, sheet.png)

let hotSwap = null
if (doHotSwap) hotSwap = await hotSwapServer(buildId)

const summaryPath = join(outDir, 'summary.md')
const reportPath = join(outDir, 'report.json')
const agentInboxPending = listAgentInbox({ pendingOnly: true }).length
const report = {
  build_id: buildId,
  commit: meta?.commit ?? '',
  source: meta?.source ?? '',
  reused_build: reusedBuild,
  prev_build: prevId,
  build_ms: buildMs,
  out_dir: outDir,
  contact_sheet: sheetPath,
  summary_md: summaryPath,
  hit_tests_passed: failedHits.length === 0,
  hit_tests: hitTests,
  checks_passed: allErrors.length === 0,
  errors: allErrors,
  warnings: allWarnings,
  agent_inbox_pending: agentInboxPending,
  hot_swap: hotSwap,
  screens: results,
}
fs.writeFileSync(reportPath, JSON.stringify(report, null, 2))

const md = [
  `# Iterate Summary — \`${buildId}\``,
  ``,
  `- **Commit:** \`${(meta?.commit ?? '').slice(0, 12)}\` (\`${meta?.mode ?? 'local'}\`) · **Build time:** \`${buildMs} ms\`${reusedBuild ? ' (reused snapshot)' : ''}`,
  `- **Compared vs:** \`${prevId ?? 'none'}\``,
  `- **Hero hit-tests:** **${hitTests.length - failedHits.length}/${hitTests.length} ${failedHits.length === 0 ? 'PASS' : 'FAIL'}**`,
  `- **Regression checks:** **${allErrors.length === 0 ? 'PASS' : 'FAIL'}** (${allErrors.length} error(s), ${allWarnings.length} warning(s))`,
  `- **Live hot-swap:** ${hotSwap ? `swapped ${hotSwap.swapped} session(s)${hotSwap.reason ? ' (' + hotSwap.reason + ')' : ''}` : 'skipped (--no-hotswap)'}`,
  `- **Agent inbox:** ${agentInboxPending} pending submission(s)`,
  `- **Artifacts:** \`${sheetPath}\`, \`${reportPath}\`, \`${summaryPath}\``,
  ``,
  `## Hero Device-Row Hit-Tests`,
  `| Screen | Device | Discovered Y | Span | Result |`,
  `| --- | --- | --- | --- | --- |`,
  ...hitTests.map((h) => `| \`${h.screen}\` | ${h.devName} | ${h.y ?? '—'} | ${h.span ? `${h.span[0]}..${h.span[1]}` : '—'} | ${h.pass ? 'PASS' : `FAIL (${h.reason ?? h.view + '/' + h.device})`} |`),
  ``,
  `## Screen Matrix`,
  `| Screen | Model | Theme / Font | Diff vs Prev | Taps | Errors | Warnings |`,
  `| --- | --- | --- | --- | --- | --- | --- |`,
  ...results.map((r) => `| \`${r.name}\` | ${r.model} | ${r.theme}/${r.font} | ${r.diff_vs_prev === null ? 'NEW' : r.diff_vs_prev + ' px'} | ${r.verified_taps} | ${r.errors} | ${r.warnings} |`),
  ...(allErrors.length
    ? [``, `## Errors`, ...allErrors.map((e) => `- \`${e.code}\` on \`${e.screen}\` (${e.target ?? e.targets?.join(', ') ?? ''}): ${e.fix_hint}`)]
    : []),
  ...(hotSwap?.sessions?.length
    ? [``, `## Hot-Swapped Live Sessions`, ...hotSwap.sessions.map((s) => `- \`${s.session_id}\` → route=\`${s.route}\` view=\`${s.preserved_view}\` activity=\`${s.preserved_activity}\` device=\`${s.preserved_device}\` theme=\`${s.preserved_theme}\``)]
    : []),
].join('\n')
fs.writeFileSync(summaryPath, md + '\n')

console.log(`\n=== ITERATE ${buildId} (${buildMs} ms) ===`)
console.log(`Hits: ${hitTests.length - failedHits.length}/${hitTests.length} ${failedHits.length === 0 ? 'PASS' : 'FAIL'} | Checks: ${allErrors.length} err, ${allWarnings.length} warn | Prev: ${prevId ?? 'none'}`)
if (hotSwap) console.log(`Hot-swap: ${hotSwap.swapped} session(s)${hotSwap.reason ? ' (' + hotSwap.reason + ')' : ''}`)
console.log(`Sheet:   ${sheetPath}`)
console.log(`Summary: ${summaryPath}`)
console.log(`Report:  ${reportPath}`)
if (failedHits.length > 0 || allErrors.length > 0) {
  if (failedHits.length > 0) console.error('HIT TEST FAILURES:', failedHits)
  if (allErrors.length > 0) console.error('CHECK ERRORS:', allErrors)
  process.exit(1)
}
