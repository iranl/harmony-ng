// Reproducible, credential-free scenario bookmarks (BookmarkV1).
import { navigateToRoute } from './routes.mjs'

const ALLOWED_MODELS = new Set(['Elite', 'Ultimate'])
const ALLOWED_FIXTURES = new Set(['five', 'theatre'])
const ALLOWED_ROUTES = new Set([
  'home',
  'hero',
  'grid',
  'devices',
  'device_detail',
  'numpad',
  'favorites',
  'menu',
  'settings',
  'theme_picker',
])

export const STARTER_BOOKMARKS = [
  {
    v: 1,
    name: 'Theatre Hero (Light)',
    model: 'Ultimate',
    fixture: 'theatre',
    options: { theme: 'light', font: 'large', layout: 'list', confirm: false, pages: true },
    route: 'hero',
    route_arg: 0,
    scroll_px: 0,
  },
  {
    v: 1,
    name: 'Theatre 4-Device (Dark)',
    model: 'Elite',
    fixture: 'theatre',
    options: { theme: 'dark', font: 'normal', layout: 'list', confirm: false, pages: true },
    route: 'hero',
    route_arg: 1,
    scroll_px: 0,
  },
  {
    v: 1,
    name: 'Custom Controls Grid (Dark)',
    model: 'Elite',
    fixture: 'theatre',
    options: { theme: 'dark', font: 'normal', layout: 'list', confirm: false, pages: true },
    route: 'grid',
    route_arg: 2,
    scroll_px: 0,
  },
  {
    v: 1,
    name: 'Denon AVR Scrolled (Five)',
    model: 'Elite',
    fixture: 'five',
    options: { theme: 'dark', font: 'large', layout: 'list', confirm: true, pages: true },
    route: 'device_detail',
    route_arg: 0,
    scroll_px: 120,
  },
]

export function validateBookmark(raw) {
  if (!raw || typeof raw !== 'object' || Array.isArray(raw)) throw Error('invalid_bookmark')
  if (raw.v !== 1) throw Error('invalid_bookmark_version')
  const name = String(raw.name ?? 'Bookmark').slice(0, 80)
  const model = ALLOWED_MODELS.has(raw.model) ? raw.model : null
  const fixture = ALLOWED_FIXTURES.has(raw.fixture) ? raw.fixture : null
  const route = ALLOWED_ROUTES.has(raw.route) ? raw.route : null
  if (!model || !fixture || !route) throw Error('invalid_bookmark')
  const opts = raw.options && typeof raw.options === 'object' ? raw.options : {}
  const cleanOpts = {
    theme: typeof opts.theme === 'string' ? opts.theme.slice(0, 24) : 'dark',
    font: ['normal', 'large', 'xlarge'].includes(opts.font) ? opts.font : 'large',
    layout: ['list', 'grid', 'carousel'].includes(opts.layout) ? opts.layout : 'list',
    language: ['en', 'de', 'fr', 'nl', 'es', 'it', 'he'].includes(opts.language) ? opts.language : 'en',
    confirm: opts.confirm === undefined ? true : !!opts.confirm,
    pages: opts.pages === undefined ? true : !!opts.pages,
    physical_nav: !!opts.physical_nav,
  }
  const route_arg =
    raw.route_arg === null || raw.route_arg === undefined
      ? null
      : Number.isInteger(raw.route_arg)
        ? Math.max(0, Math.min(32, raw.route_arg))
        : null
  const scroll_px = Math.max(0, Math.min(2000, Number(raw.scroll_px) | 0))
  return { v: 1, name, model, fixture, options: cleanOpts, route, route_arg, scroll_px }
}

export function inferRoute(state) {
  const isTheatre = state.fixture === 'theatre'
  let route = 'home',
    route_arg = null
  if (state.view === 'activities') route = 'home'
  else if (state.view === 'commands') {
    if (isTheatre && state.activity === '4') {
      route = 'grid'
      route_arg = 2
    } else if (isTheatre && state.activity === '9') {
      route = 'hero'
      route_arg = 1
    } else {
      route = 'hero'
      route_arg = 0
    }
  } else if (state.view === 'devices') {
    if (state.device >= 0) {
      route = 'device_detail'
      route_arg = state.device
    } else route = 'devices'
  } else if (state.view === 'numpad') route = 'numpad'
  else if (state.view === 'favorites') route = 'favorites'
  else if (state.view === 'menu') route = 'menu'
  else if (state.view === 'settings') route = state.settings_page === 11 ? 'theme_picker' : 'settings'
  return { route, route_arg }
}

export function captureBookmark(home, name = '') {
  const s = home.state()
  const { route, route_arg } = inferRoute(s)
  return validateBookmark({
    v: 1,
    name: name || `${s.model} · ${s.fixture} · ${route}`,
    model: s.model,
    fixture: s.fixture,
    options: {
      theme: s.theme || s.options?.theme || 'dark',
      font: s.options?.font ?? 'large',
      layout: s.options?.layout ?? 'list',
      language: s.options?.language ?? 'en',
      confirm: s.options?.confirm ?? true,
      pages: s.options?.pages ?? true,
      physical_nav: s.options?.physical_nav ?? false,
    },
    route,
    route_arg,
    scroll_px: s.scroll_px ?? 0,
  })
}

export async function scrollToOffset(home, targetPx, owner = 'bookmark') {
  if (!targetPx || targetPx <= 0) return
  const seen = new Set()
  for (let i = 0; i < 16; i++) {
    const cur = home.f.read().scroll_px
    const delta = targetPx - cur
    if (Math.abs(delta) <= 10 || seen.has(cur)) break
    seen.add(cur)
    const step = Math.max(-160, Math.min(160, delta))
    const y0 = step > 0 ? 240 : 90
    const y1 = Math.max(46, Math.min(280, y0 - step))
    const duration_ms = Math.abs(delta) <= 120 ? 750 : 400
    home.input({ type: 'swipe', x: 120, y: y0, to_x: 120, to_y: y1, duration_ms }, owner)
    home.advance({ until: 'idle', budget_ms: 1200 })
    if (home.f.read().scroll_px === cur) break
  }
}

export async function applyBookmark(runtime, client, sessionId, rawBookmark, buildIdOverride = null) {
  const b = validateBookmark(rawBookmark)
  const existing = sessionId ? runtime.homes.get(sessionId) : null
  const build_id = buildIdOverride ?? existing?.config.build_id
  if (!build_id) throw Error('missing_build')

  let home
  if (existing) {
    const prevClock = existing.config.clock_mode
    await runtime.run(client, 'reset', {
      session_id: existing.id,
      build_id,
      fixture: b.fixture,
      options: b.options,
    })
    home = runtime.homes.get(existing.id)
    home.config.model = b.model
    home.config.clock_mode = prevClock
  } else {
    const started = await runtime.run(client, 'start', {
      build_id,
      model: b.model,
      fixture: b.fixture,
      seed: 20261219,
      clock_mode: 'manual',
      options: b.options,
    })
    home = runtime.homes.get(started.session_id)
  }

  await navigateToRoute(home, b.route, b.route_arg, 'bookmark')
  if (b.scroll_px > 0) await scrollToOffset(home, b.scroll_px, 'bookmark')
  home.presented()
  home.rev++
  return { bookmark: b, state: home.state() }
}
