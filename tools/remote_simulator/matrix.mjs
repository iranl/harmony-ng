// Configurable, labelled scenario/theme matrix contact sheets with build identity banners.
// CLI: node matrix.mjs [build_id] [--preset all-themes|theatre|fonts] [--themes a,b] [--routes r1,r2] [--cols N] [--scale 1|2] [--out <DIR>]
import fs from 'node:fs'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import { pathToFileURL } from 'node:url'
import { Runtime } from './runtime.mjs'
import { catalog } from './firmware.mjs'
import { navigateToRoute } from './routes.mjs'
import { runScreenChecks } from './checks.mjs'
import { png, sha } from './frame.mjs'
import { blit565, drawText565, fillRect565, rgb565, strokeRect565, upscaleInt565 } from './bitmap-font.mjs'

export function renderLabelledSheet(tiles, { title, subtitle = '', cols = 5, scale = 1 } = {}) {
  const tw = 240 * scale
  const th = 320 * scale
  const gap = 8
  const bannerH = subtitle ? 44 : 28
  const labelH = 26
  const c = Math.max(1, Math.min(cols, tiles.length || 1))
  const rows = Math.ceil((tiles.length || 1) / c)
  const w = c * tw + (c + 1) * gap
  const h = bannerH + rows * (th + labelH) + (rows + 1) * gap
  const bg = rgb565(17, 23, 30)
  const bar = rgb565(26, 36, 48)
  const header = rgb565(12, 18, 25)
  const white = rgb565(233, 239, 244)
  const muted = rgb565(152, 170, 187)
  const ok = rgb565(133, 224, 206)
  const bad = rgb565(255, 90, 95)
  const warn = rgb565(255, 183, 3)

  const canvas = Buffer.alloc(w * h * 2)
  fillRect565(canvas, w, h, 0, 0, w, h, bg)
  fillRect565(canvas, w, h, 0, 0, w, bannerH, header)
  drawText565(canvas, w, h, 10, 9, title, ok, 1, w - 20)
  if (subtitle) drawText565(canvas, w, h, 10, 26, subtitle, muted, 1, w - 20)

  tiles.forEach((tile, idx) => {
    const col = idx % c
    const row = Math.floor(idx / c)
    const cx = gap + col * (tw + gap)
    const cy = bannerH + gap + row * (th + labelH + gap)
    const badgeColor = tile.status === 'FAIL' ? bad : tile.badge?.startsWith('d') ? warn : ok
    fillRect565(canvas, w, h, cx, cy, tw, labelH, bar)
    drawText565(canvas, w, h, cx + 6, cy + 5, tile.label, white, 1, tw - 12)
    drawText565(canvas, w, h, cx + 6, cy + 15, tile.sublabel ?? '', tile.status === 'FAIL' ? bad : muted, 1, tw - 66)
    if (tile.badge) {
      drawText565(canvas, w, h, cx + tw - Math.min(58, tile.badge.length * 6 + 6), cy + 15, tile.badge, badgeColor, 1, 56)
    }
    const img = scale > 1 ? upscaleInt565(tile.raw, 240, 320, scale) : tile.raw
    blit565(canvas, w, h, img, tw, th, cx, cy + labelH)
    strokeRect565(canvas, w, h, cx, cy + labelH, tw, th, tile.status === 'FAIL' ? bad : rgb565(56, 70, 84))
  })
  return { buffer: canvas, width: w, height: h, png: png(canvas, 1, w, h) }
}

export function buildMatrixCases(buildId, { preset = 'all-themes', themes = null, routes = null, fonts = null, models = null } = {}) {
  const meta = catalog.get(buildId)?.meta
  const installed = meta?.themes ?? ['dark', 'light', 'classic']
  if (themes?.length || routes?.length) {
    const ths = (themes?.length ? themes : ['dark', 'light']).filter((t) => installed.includes(t))
    const rts = routes?.length ? routes : ['hero']
    const fts = fonts?.length ? fonts : ['large']
    const mds = models?.length ? models : ['Ultimate']
    const out = []
    for (const r of rts)
      for (const t of ths)
        for (const f of fts)
          for (const m of mds)
            out.push({ name: `${r}_${t}_${f}_${m}`, model: m, theme: t, font: f, route: r, arg: r === 'grid' ? 2 : r === 'hero' ? 0 : null })
    return out
  }
  if (preset === 'fonts') {
    const out = []
    for (const f of ['normal', 'large', 'xlarge']) {
      out.push({ name: `hero_${f}_light`, model: 'Ultimate', theme: 'light', font: f, route: 'hero', arg: 0 })
      out.push({ name: `detail_${f}_dark`, model: 'Elite', theme: 'dark', font: f, route: 'device_detail', arg: 1 })
    }
    return out
  }
  if (preset === 'theatre') {
    return [
      { name: '01_theatre_light_large_hero', model: 'Ultimate', theme: 'light', font: 'large', route: 'hero', arg: 0 },
      { name: '02_theatre_dark_hero', model: 'Elite', theme: 'dark', font: 'normal', route: 'hero', arg: 0 },
      { name: '03_theatre_dark_4devs_xlarge', model: 'Elite', theme: 'dark', font: 'xlarge', route: 'hero', arg: 1 },
      { name: '04_theatre_classic_hero', model: 'Elite', theme: 'classic', font: 'normal', route: 'hero', arg: 0 },
      { name: '05_theatre_colourful_hero', model: 'Ultimate', theme: installed.includes('colourful') ? 'colourful' : installed[0], font: 'normal', route: 'hero', arg: 0 },
      { name: '06_controls_grid_light', model: 'Ultimate', theme: 'light', font: 'large', route: 'grid', arg: 2 },
      { name: '07_controls_grid_dark', model: 'Elite', theme: 'dark', font: 'normal', route: 'grid', arg: 2 },
      { name: '08_activities_home_light', model: 'Ultimate', theme: 'light', font: 'large', route: 'home', arg: null },
    ]
  }
  const out = []
  for (const t of installed) {
    out.push({ name: `hero_${t}`, model: 'Ultimate', theme: t, font: 'large', route: 'hero', arg: 0 })
    out.push({ name: `grid_${t}`, model: 'Elite', theme: t, font: 'normal', route: 'grid', arg: 2 })
  }
  return out
}

export async function runMatrix(buildId, opts = {}) {
  const { preset = 'all-themes', cols = 5, scale = 1, verify = true } = opts
  const cases = buildMatrixCases(buildId, opts)
  const meta = catalog.get(buildId)?.meta
  const rt = new Runtime()
  const tiles = []
  const records = []
  for (let i = 0; i < cases.length; i++) {
    const c = cases[i]
    const s = await rt.run('matrix', 'start', {
      build_id: buildId,
      model: c.model,
      fixture: 'theatre',
      seed: 20261219,
      clock_mode: 'manual',
      options: { theme: c.theme, font: c.font, layout: 'list', confirm: false },
    })
    const home = rt.homes.get(s.session_id)
    await navigateToRoute(home, c.route, c.arg, 'matrix')
    const raw = home.f.raw()
    const check = verify ? runScreenChecks(home, c.name, { verifyTaps: true }) : { passed: true, errors: [], warnings: [], verified_taps: 0 }
    tiles.push({
      label: `#${String(i + 1).padStart(2, '0')} ${c.route} | ${c.theme}`,
      sublabel: `${c.model.slice(0, 3)} ${c.font} err:${check.errors.length} w:${check.warnings.length}`,
      badge: check.passed ? 'OK' : 'FAIL',
      status: check.passed ? 'OK' : 'FAIL',
      raw,
    })
    records.push({ name: c.name, model: c.model, theme: c.theme, font: c.font, route: c.route, raw_sha256: sha(raw), passed: check.passed, errors: check.errors, warnings: check.warnings })
    await rt.run('matrix', 'close', { session_id: s.session_id })
  }
  const sheet = renderLabelledSheet(tiles, {
    title: `BUILD ${buildId} | ${(meta?.commit ?? '').slice(0, 8)} (${meta?.mode ?? 'local'}) | ${cases.length} SCREENS | PRESET ${preset}`,
    subtitle: `SRC ${(meta?.source ?? '').slice(0, 8)} | THEME_SRC ${(meta?.themes_source ?? '').slice(0, 8)} | ${records.filter((r) => !r.passed).length} FAIL`,
    cols,
    scale,
  })
  return { build_id: buildId, preset, commit: meta?.commit ?? '', source: meta?.source ?? '', screens: records, sheet }
}

if (import.meta.url === pathToFileURL(process.argv[1]).href) {
  const argv = process.argv.slice(2)
  const opts = { preset: 'all-themes', cols: 5, scale: 1 }
  let buildId = null,
    outDir = join(tmpdir(), 'hng-sim-matrix')
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === '--preset' && argv[i + 1]) opts.preset = argv[++i]
    else if (argv[i] === '--themes' && argv[i + 1]) opts.themes = argv[++i].split(',')
    else if (argv[i] === '--routes' && argv[i + 1]) opts.routes = argv[++i].split(',')
    else if (argv[i] === '--fonts' && argv[i + 1]) opts.fonts = argv[++i].split(',')
    else if (argv[i] === '--models' && argv[i + 1]) opts.models = argv[++i].split(',')
    else if (argv[i] === '--cols' && argv[i + 1]) opts.cols = Number(argv[++i]) || 5
    else if (argv[i] === '--scale' && argv[i + 1]) opts.scale = Number(argv[++i]) === 2 ? 2 : 1
    else if (argv[i] === '--out' && argv[i + 1]) outDir = argv[++i]
    else if (!argv[i].startsWith('-') && !buildId) buildId = argv[i]
  }
  buildId = buildId ?? 'm2'
  fs.mkdirSync(outDir, { recursive: true })
  const res = await runMatrix(buildId, opts)
  const pngPath = join(outDir, `matrix-${buildId}-${opts.preset}.png`)
  const jsonPath = join(outDir, `matrix-${buildId}-${opts.preset}.json`)
  fs.writeFileSync(pngPath, res.sheet.png)
  const { sheet, ...meta } = res
  fs.writeFileSync(jsonPath, JSON.stringify({ ...meta, width: sheet.width, height: sheet.height, png: pngPath }, null, 2))
  console.log(JSON.stringify({ build_id: buildId, preset: opts.preset, count: res.screens.length, failed: res.screens.filter((r) => !r.passed).length, png: pngPath, json: jsonPath }, null, 2))
}
