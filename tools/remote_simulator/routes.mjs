// Quick route presets using ONLY real firmware inputs and probe() hit discovery.
export const ROUTES = [
  { id: 'home', label: 'Home' },
  { id: 'hero', label: 'Hero' },
  { id: 'grid', label: 'Grid' },
  { id: 'devices', label: 'Devices' },
  { id: 'device_detail', label: 'Dev detail' },
  { id: 'numpad', label: 'Numpad' },
  { id: 'favorites', label: 'Favorites' },
  { id: 'settings', label: 'Settings' },
  { id: 'theme_picker', label: 'Theme picker' },
]

const centerOf = (r) => ({ x: Math.round(r.x + r.w / 2), y: Math.round(r.y + r.h / 2) })
const settle = (home, budget_ms = 3000) => home.advance({ until: 'idle', budget_ms })
const actKey = (home) => (home.config.model === 'Elite' ? 'Activities' : 'Star')
const devKey = (home) => (home.config.model === 'Elite' ? 'Devices' : 'Home')

function tapRegion(home, r, owner) {
  const pt = centerOf(r)
  home.input({ type: 'tap', x: pt.x, y: pt.y }, owner)
  settle(home)
}

function dismissOverlays(home, owner) {
  for (let i = 0; i < 4; i++) {
    const s = home.f.read()
    if (s.view === 'menu' || s.view === 'link') {
      home.input({ type: 'key', key: 'Back' }, owner)
      settle(home, 800)
    } else break
  }
}

function goHome(home, owner) {
  dismissOverlays(home, owner)
  if (!home.light) home.power(true)
  if (home.f.read().view !== 'activities') {
    home.input({ type: 'key', key: actKey(home) }, owner)
    settle(home, 1000)
  }
  // If still on a subview, press UI Back up to 4 times.
  for (let i = 0; i < 4 && home.f.read().view !== 'activities'; i++) {
    home.input({ type: 'key', key: 'Back' }, owner)
    settle(home, 800)
  }
}

function startActivity(home, targetIdx, owner) {
  goHome(home, owner)
  // Scroll down if the requested activity index isn't currently visible.
  for (let attempt = 0; attempt < 4; attempt++) {
    const p = home.probe()
    const row = p.regions.find((r) => r.kind === 'activity' && r.index === targetIdx)
    if (row) {
      tapRegion(home, row, owner)
      if (home.f.read().confirm === targetIdx) tapRegion(home, row, owner)
      settle(home, 3000)
      return home.f.read()
    }
    home.input({ type: 'swipe', x: 120, y: 240, to_x: 120, to_y: 80, duration_ms: 260 }, owner)
    settle(home, 1000)
  }
  return home.f.read()
}

function openMenu(home, owner) {
  dismissOverlays(home, owner)
  const p = home.probe()
  const gear = p.regions.find((r) => r.kind === 'header' && r.dispatch === 'open_menu')
  if (gear) {
    tapRegion(home, gear, owner)
    if (home.f.read().view === 'menu') return true
  }
  const k = actKey(home)
  home.input({ type: 'key_down', key: k }, owner)
  home.advance({ ms: 1000 })
  home.input({ type: 'key_up', key: k }, owner)
  settle(home, 600)
  return home.f.read().view === 'menu'
}

export async function navigateToRoute(home, route, arg = null, owner = 'route') {
  if (!home.light) home.power(true)
  const isTheatre = home.config.fixture === 'theatre'
  const heroIdx =
    Number.isInteger(arg) && (route === 'hero' || route === 'grid')
      ? arg
      : route === 'grid' && isTheatre
        ? 2
        : 0

  if (route === 'home') {
    goHome(home, owner)
  } else if (route === 'hero' || route === 'grid') {
    startActivity(home, heroIdx, owner)
  } else if (route === 'devices') {
    dismissOverlays(home, owner)
    home.input({ type: 'key', key: devKey(home) }, owner)
    settle(home, 1200)
    if (home.f.read().device >= 0) {
      home.input({ type: 'key', key: 'Back' }, owner)
      settle(home, 800)
    }
  } else if (route === 'device_detail') {
    await navigateToRoute(home, 'devices', null, owner)
    const devIdx = Number.isInteger(arg) ? arg : isTheatre ? 1 : 0
    for (let attempt = 0; attempt < 4; attempt++) {
      const p = home.probe()
      const row = p.regions.find((r) => r.kind === 'device_row' && r.index === devIdx)
      if (row) {
        tapRegion(home, row, owner)
        break
      }
      home.input({ type: 'swipe', x: 120, y: 240, to_x: 120, to_y: 80, duration_ms: 260 }, owner)
      settle(home, 1000)
    }
  } else if (route === 'numpad') {
    const s = home.f.read()
    if (!s.activity || s.activity === '-1' || (s.view !== 'commands' && s.view !== 'numpad')) {
      startActivity(home, 0, owner)
    }
    for (let i = 0; i < 2 && home.f.read().view !== 'numpad'; i++) {
      home.input({ type: 'swipe', x: 196, y: 160, to_x: 44, to_y: 160, duration_ms: 128 }, owner)
      settle(home, 1000)
    }
  } else if (route === 'favorites') {
    const s = home.f.read()
    if (!s.activity || s.activity === '-1') startActivity(home, 0, owner)
    for (let i = 0; i < 3 && home.f.read().view !== 'favorites'; i++) {
      home.input({ type: 'swipe', x: 196, y: 160, to_x: 44, to_y: 160, duration_ms: 128 }, owner)
      settle(home, 1000)
    }
  } else if (route === 'menu') {
    const s = home.f.read()
    if (!s.activity || s.activity === '-1') startActivity(home, 0, owner)
    openMenu(home, owner)
  } else if (route === 'settings' || route === 'theme_picker') {
    const s = home.f.read()
    if (!s.activity || s.activity === '-1') startActivity(home, 0, owner)
    if (openMenu(home, owner)) {
      const mp = home.probe()
      const settingsRow = mp.regions.find((r) => r.dispatch === 'goto_settings')
      if (settingsRow) tapRegion(home, settingsRow, owner)
      else {
        home.input({ type: 'key', key: 'Down' }, owner)
        home.input({ type: 'key', key: 'OK' }, owner)
        settle(home, 1000)
      }
    }
    if (route === 'theme_picker' && home.f.read().view === 'settings') {
      // Categories -> Display (index 1) -> Theme (index 6) -> Colour (index 0)
      const step = (idx, expectPage) => {
        const p = home.probe()
        const row = p.regions.find((r) => r.kind === 'setting' && r.index === idx)
        if (!row) return false
        tapRegion(home, row, owner)
        return expectPage === undefined || home.f.read().settings_page === expectPage
      }
      if (step(1, 2)) {
        if (!step(6, 10)) {
          home.input({ type: 'swipe', x: 120, y: 240, to_x: 120, to_y: 90, duration_ms: 260 }, owner)
          settle(home, 800)
          step(6, 10)
        }
        if (home.f.read().settings_page === 10) step(0, 11)
      }
    }
  } else {
    throw Error('unknown_route')
  }
  home.presented()
  home.rev++
  return home.state()
}
