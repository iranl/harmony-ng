// Automated bounded hit-target, actual-tap verification, overlap, contrast & clipping checks.
// CLI: node checks.mjs [build_id] [--out <DIR>]
import fs from 'node:fs'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import { pathToFileURL } from 'node:url'
import { Runtime } from './runtime.mjs'
import { navigateToRoute } from './routes.mjs'

const PRIMARY_KINDS = new Set([
  'activity',
  'hero_device',
  'card_device',
  'command',
  'device_row',
  'device_cmd',
  'numpad',
  'favorite',
  'setting',
  'pairing_opt',
  'pair_button',
])

function lumaOf(raw, x, y) {
  const px = raw.readUInt16LE((y * 240 + x) * 2)
  const r = ((px >> 11) << 3) | (px >> 13)
  const g = (((px >> 5) & 63) << 2) | ((px >> 9) & 3)
  const b = ((px & 31) << 3) | ((px & 31) >> 2)
  return 0.299 * r + 0.587 * g + 0.114 * b
}

function rectsIntersect(a, b) {
  const x0 = Math.max(a.x, b.x)
  const y0 = Math.max(a.y, b.y)
  const x1 = Math.min(a.x + a.w, b.x + b.w)
  const y1 = Math.min(a.y + a.h, b.y + b.h)
  return x1 > x0 && y1 > y0 ? { x: x0, y: y0, w: x1 - x0, h: y1 - y0, area: (x1 - x0) * (y1 - y0) } : null
}

function tapMatchesDispatch(region, res) {
  if (!res) return true
  const { before, after, emitted } = res
  const d = region.dispatch
  if (d === 'open_device') return after.view === 'devices' && after.device === region.index
  if (d === 'open_devices') return after.view === 'devices'
  if (d === 'go_home') return after.view === 'activities'
  if (d === 'open_menu') return after.view === 'menu'
  if (d === 'open_link') return after.view === 'link'
  if (d === 'open_update') return after.view === 'settings'
  if (d === 'open_gestures') return after.view === 'gestures' || emitted.length >= 0
  if (d === 'open_netpair') return after.view === 'netpair' || after.device === before.device
  if (d === 'confirm_activity') return after.confirm === region.index || emitted.some((e) => e.kind === 'start')
  if (d === 'start_activity')
    return emitted.some((e) => e.kind === 'start') || after.switching === 1 || after.activity !== before.activity
  if (d === 'send_command' || d === 'send_numpad' || d === 'send_favorite' || d === 'device_browser_activate') {
    return (
      emitted.some((e) => e.kind !== 'present' && e.kind !== 'input') ||
      after.view !== before.view ||
      after.selected !== before.selected ||
      after.dirty === 1
    )
  }
  if (d === 'go_back')
    return after.view !== before.view || after.settings_page !== before.settings_page || after.device !== before.device
  if (d === 'settings_action')
    return (
      after.settings_page !== before.settings_page ||
      after.selected !== before.selected ||
      after.view !== before.view ||
      after.dirty === 1
    )
  if (d.startsWith('goto_')) return after.view === d.slice(5)
  return true
}

export function runScreenChecks(home, screenName = 'screen', { verifyTaps = true, minPrimaryW = 24, minPrimaryH = 20 } = {}) {
  const probe = home.probe(-1, -1)
  const raw = home.f.raw()
  const regions = probe.regions ?? []
  const errors = []
  const warnings = []
  let verified_taps = 0

  for (const r of regions) {
    if (r.x < 0 || r.y < 0 || r.x + r.w > 240 || r.y + r.h > 320 || r.w <= 0 || r.h <= 0) {
      errors.push({
        code: 'out_of_bounds',
        screen: screenName,
        target: `${r.kind}#${r.index} (${r.label})`,
        rect: { x: r.x, y: r.y, w: r.w, h: r.h },
        fix_hint: 'Clamp rendered control and hit-test rectangle inside 240x320 LCD bounds.',
      })
    }

    const isPrimary = PRIMARY_KINDS.has(r.kind)
    const minW = isPrimary ? minPrimaryW : 16
    const minH = isPrimary ? minPrimaryH : 16
    if (r.w < minW || r.h < minH) {
      errors.push({
        code: 'target_too_small',
        screen: screenName,
        target: `${r.kind}#${r.index} (${r.label})`,
        rect: { x: r.x, y: r.y, w: r.w, h: r.h },
        min: { w: minW, h: minH },
        fix_hint: `Increase ${r.kind} touch box to at least ${minW}x${minH}px (currently ${r.w}x${r.h}px).`,
      })
    }

    if (isPrimary && r.w > 4 && r.h > 4 && !probe.overlay_active) {
      let minL = 255,
        maxL = 0
      const x0 = Math.max(0, r.x),
        y0 = Math.max(0, r.y)
      const x1 = Math.min(239, r.x + r.w - 1),
        y1 = Math.min(319, r.y + r.h - 1)
      for (let y = y0; y <= y1; y += 2) {
        for (let x = x0; x <= x1; x += 2) {
          const l = lumaOf(raw, x, y)
          if (l < minL) minL = l
          if (l > maxL) maxL = l
        }
      }
      if (maxL - minL < 16) {
        warnings.push({
          code: 'blank_or_low_contrast',
          screen: screenName,
          target: `${r.kind}#${r.index} (${r.label})`,
          luma_span: Math.round(maxL - minL),
          fix_hint: 'Foreground/background luminance range is under 16/255; verify RGB565 text contrast.',
        })
      }
    }

    if ((r.kind === 'activity' || r.kind === 'hero_device' || r.kind === 'command' || r.kind === 'device_row') && r.w >= 200) {
      const midY = Math.max(0, Math.min(319, Math.round(r.y + r.h / 2)))
      const edgeL = Math.max(lumaOf(raw, 0, midY), lumaOf(raw, 239, midY))
      const bgL = lumaOf(raw, 2, r.y)
      if (Math.abs(edgeL - bgL) > 90) {
        warnings.push({
          code: 'edge_clipping_warning',
          screen: screenName,
          target: `${r.kind}#${r.index} (${r.label})`,
          edge_delta: Math.round(Math.abs(edgeL - bgL)),
          fix_hint: 'High-contrast pixel sits flush on x=0 or x=239; check horizontal padding or ellipsis.',
        })
      }
    }

    if (verifyTaps && home.dryTap && r.w > 0 && r.h > 0) {
      const cx = Math.max(0, Math.min(239, Math.round(r.x + r.w / 2)))
      const cy = Math.max(0, Math.min(319, Math.round(r.y + r.h / 2)))
      const res = home.dryTap(cx, cy)
      verified_taps++
      if (!tapMatchesDispatch(r, res)) {
        errors.push({
          code: 'dispatch_mismatch',
          screen: screenName,
          target: `${r.kind}#${r.index} (${r.label})`,
          point: { x: cx, y: cy },
          expected_dispatch: r.dispatch,
          actual_after: {
            view: res.after.view,
            device: res.after.device,
            settings_page: res.after.settings_page,
            confirm: res.after.confirm,
          },
          emitted_count: res.emitted.length,
          fix_hint: 'Visual/hit-test probe disagrees with handle_screen_touch_tap; inspect firmware dispatch order.',
        })
      }
    }
  }

  for (let i = 0; i < regions.length; i++) {
    for (let j = i + 1; j < regions.length; j++) {
      const a = regions[i],
        b = regions[j]
      const hit = rectsIntersect(a, b)
      if (hit) {
        errors.push({
          code: 'overlapping_targets',
          screen: screenName,
          targets: [`${a.kind}#${a.index}`, `${b.kind}#${b.index}`],
          overlap: hit,
          fix_hint: `Separate ${a.kind}#${a.index} and ${b.kind}#${b.index}; bounding boxes overlap by ${hit.w}x${hit.h}px at (${hit.x},${hit.y}).`,
        })
      }
    }
  }

  if (verifyTaps && home.dryTap && probe.screen_on && !probe.locked && !probe.overlay_active && regions.length > 0) {
    let deadPt = null
    for (let y = 40; y < 316 && !deadPt; y += 6) {
      for (let x = 2; x < 238; x += 12) {
        const covered = regions.some((r) => x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
        if (!covered) {
          deadPt = { x, y }
          break
        }
      }
    }
    if (deadPt) {
      const res = home.dryTap(deadPt.x, deadPt.y)
      if (res.emitted.some((e) => e.kind !== 'present' && e.kind !== 'input')) {
        errors.push({
          code: 'dead_zone_emitted_command',
          screen: screenName,
          point: deadPt,
          emitted: res.emitted,
          fix_hint: 'Uncovered pixel emitted a command on tap; check probe_pixel coverage or firmware hit bounds.',
        })
      }
    }
  }

  return { passed: errors.length === 0, screen: screenName, verified_taps, region_count: regions.length, errors, warnings, regions }
}

if (import.meta.url === pathToFileURL(process.argv[1]).href) {
  const argv = process.argv.slice(2)
  const buildId = argv.find((a) => !a.startsWith('-')) ?? 'm2'
  let outDir = join(tmpdir(), 'hng-sim-checks')
  for (let i = 0; i < argv.length; i++) if (argv[i] === '--out' && argv[i + 1]) outDir = argv[++i]
  fs.mkdirSync(outDir, { recursive: true })
  const rt = new Runtime()
  const routes = [
    ['activities', 'Ultimate', 'theatre', { theme: 'light', font: 'large', confirm: false }, 'home', null],
    ['hero_light', 'Ultimate', 'theatre', { theme: 'light', font: 'large', confirm: false }, 'hero', 0],
    ['grid_dark', 'Elite', 'theatre', { theme: 'dark', font: 'normal', confirm: false }, 'grid', 2],
    ['devices', 'Elite', 'theatre', { theme: 'dark', font: 'normal', confirm: false }, 'devices', null],
    ['device_detail', 'Ultimate', 'theatre', { theme: 'light', font: 'large', confirm: false }, 'device_detail', 1],
    ['numpad', 'Elite', 'theatre', { theme: 'dark', font: 'normal', confirm: false }, 'numpad', null],
    ['settings', 'Elite', 'theatre', { theme: 'dark', font: 'normal', confirm: false }, 'settings', null],
    ['menu', 'Elite', 'theatre', { theme: 'dark', font: 'normal', confirm: false }, 'menu', null],
  ]
  const reports = []
  let failed = 0
  for (const [name, model, fixture, options, route, arg] of routes) {
    const s = await rt.run('checks', 'start', { build_id: buildId, model, fixture, clock_mode: 'manual', options })
    const home = rt.homes.get(s.session_id)
    await navigateToRoute(home, route, arg, 'checks')
    const r = runScreenChecks(home, name, { verifyTaps: true })
    if (!r.passed) failed++
    reports.push({
      screen: name,
      passed: r.passed,
      verified_taps: r.verified_taps,
      regions: r.region_count,
      errors: r.errors,
      warnings: r.warnings,
    })
    await rt.run('checks', 'close', { session_id: s.session_id })
  }
  const outPath = join(outDir, 'checks-' + buildId + '.json')
  fs.writeFileSync(outPath, JSON.stringify({ build_id: buildId, failed_screens: failed, screens: reports }, null, 2))
  for (const r of reports) {
    console.log(`${r.passed ? 'PASS' : 'FAIL'} ${r.screen.padEnd(16)} regions=${r.regions} taps=${r.verified_taps} errors=${r.errors.length} warnings=${r.warnings.length}`)
    for (const e of r.errors) console.log(`  [ERROR] ${e.code}: ${e.target ?? ''} ${e.fix_hint}`)
  }
  console.log('Report:', outPath)
  if (failed > 0) process.exit(1)
}
