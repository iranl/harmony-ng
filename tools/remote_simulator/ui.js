const $ = (id) => document.getElementById(id)
const token = location.hash.slice(1),
  client = crypto.randomUUID()
let state,
  id,
  stamp,
  scale = 'fit',
  usePhoto = true,
  photos = { Elite: false, Ultimate: false },
  knownBuilds = [],
  lastBuilds = '',
  busy = false,
  lastList = '',
  queue = Promise.resolve(),
  pointer

// Measured button rectangles [key, x0, y0, x1, y1] for optional local handset photos (SIM_PHOTO_DIR).
const ELITE_SIZE = [160, 515]
const ELITE_BUTTONS = [
  ['Power', 30, 19, 56, 32],
  ['Activities', 25, 210, 64, 225],
  ['Devices', 93, 210, 131, 225],
  ['Rewind', 24, 237, 60, 253],
  ['Play', 68, 237, 90, 255],
  ['Forward', 97, 237, 133, 253],
  ['Record', 24, 257, 60, 273],
  ['Pause', 68, 256, 90, 273],
  ['Stop', 97, 257, 133, 273],
  ['Exit', 24, 279, 71, 294],
  ['Menu', 86, 279, 133, 294],
  ['VolumeUp', 23, 299, 46, 326],
  ['VolumeDown', 23, 327, 46, 355],
  ['ChannelUp', 111, 299, 134, 326],
  ['ChannelDown', 111, 327, 134, 355],
  ['Up', 61, 296, 97, 313],
  ['Left', 47, 313, 65, 341],
  ['OK', 65, 313, 93, 341],
  ['Right', 93, 313, 111, 341],
  ['Down', 61, 341, 97, 358],
  ['Mute', 24, 359, 71, 374],
  ['BackRF', 86, 359, 133, 374],
  ['DVR', 24, 382, 59, 397],
  ['Guide', 61, 382, 96, 397],
  ['Info', 98, 382, 133, 397],
  ['Red', 25, 404, 46, 416],
  ['Green', 53, 404, 74, 416],
  ['Yellow', 82, 404, 103, 416],
  ['Blue', 111, 404, 132, 416],
  ['Light', 24, 421, 60, 437],
  ['RockerUp', 68, 421, 90, 439],
  ['Plug', 97, 421, 133, 437],
  ['LightOff', 24, 442, 60, 458],
  ['RockerDown', 68, 440, 90, 458],
  ['PlugOff', 97, 442, 133, 458],
]
const ULTIMATE_SIZE = [152, 503]
const ULTIMATE_BUTTONS = [
  ['Power', 26, 39, 52, 53],
  ['Rewind', 20, 60, 56, 76],
  ['Play', 64, 60, 87, 78],
  ['Forward', 95, 60, 131, 76],
  ['Record', 20, 81, 56, 97],
  ['Pause', 64, 79, 87, 97],
  ['Stop', 95, 81, 131, 97],
  ['Star', 32, 109, 60, 124],
  ['Home', 92, 109, 120, 124],
  ['Exit', 20, 289, 69, 304],
  ['Menu', 83, 289, 131, 304],
  ['VolumeUp', 20, 309, 42, 338],
  ['VolumeDown', 20, 339, 42, 367],
  ['ChannelUp', 109, 309, 131, 338],
  ['ChannelDown', 109, 339, 131, 367],
  ['Up', 58, 305, 94, 323],
  ['Left', 42, 323, 61, 353],
  ['OK', 61, 323, 90, 353],
  ['Right', 90, 323, 109, 353],
  ['Down', 58, 353, 94, 370],
  ['Mute', 20, 372, 68, 387],
  ['BackRF', 83, 372, 131, 387],
  ['DVR', 20, 396, 55, 412],
  ['Guide', 57, 396, 94, 412],
  ['Info', 96, 396, 131, 412],
  ['Red', 21, 420, 43, 433],
  ['Green', 50, 420, 72, 433],
  ['Yellow', 79, 420, 102, 433],
  ['Blue', 109, 420, 130, 433],
]
const ACTIVITY_NAMES = {
  five: { 1: 'Apple TV', 2: 'Shield TV', 3: 'DVR', 4: 'Sonos Lounge', 5: 'DAB Radio', '-1': 'Power Off' },
  theatre: { 2: 'Watch Apple TV', 9: 'Cinema 4-Device', 4: 'Custom Controls', '-1': 'Power Off' },
}
async function api(op, args = {}) {
  const r = await fetch('/api', {
    method: 'POST',
    headers: { 'X-Simulator': token },
    body: JSON.stringify({ client, op, args }),
    keepalive: op === 'release',
  })
  if (!r.ok) throw Error('Use the complete local simulator URL')
  const data = await r.json()
  if (data.error) throw Error(data.error)
  return data
}
const message = (e) => {
  $('error').textContent = e.message
}
function action(op, args = {}, after) {
  const session_id = id
  queue = queue
    .then(async () => {
      $('error').textContent = ''
      const data = await api(op, op === 'start' || op === 'release' ? args : { session_id, ...args })
      after?.(data)
    })
    .catch(message)
}
const input = (events) => action('input', { events })
const key = (key) => input({ type: 'key', key })
function select(next) {
  action('release')
  pointer = null
  id = next
  stamp = null
}
const button = (k, label = k) => '<button title="' + k + '" data-key="' + k + '">' + label + '</button>'
const row = (keys, cls = '') =>
  '<div class="row ' +
  cls +
  '">' +
  keys.map((k) => (Array.isArray(k) ? button(...k) : button(k))).join('') +
  '</div>'
function hitButton(def, [w, h]) {
  const [k, x0, y0, x1, y1] = def
  const b = document.createElement('button')
  b.type = 'button'
  b.className = 'hit'
  b.dataset.key = k
  b.title = k
  b.setAttribute('aria-label', k)
  b.style.left = ((x0 / w) * 100).toFixed(3) + '%'
  b.style.top = ((y0 / h) * 100).toFixed(3) + '%'
  b.style.width = (((x1 - x0) / w) * 100).toFixed(3) + '%'
  b.style.height = (((y1 - y0) / h) * 100).toFixed(3) + '%'
  if (k === 'OK') b.style.borderRadius = '50%'
  return b
}
function shell(model) {
  const elite = model === 'Elite'
  const r = $('remote')
  const showPhoto = usePhoto && !!photos[model]
  $('shell-mode').hidden = !photos[model]
  $('shell-mode').textContent = showPhoto ? 'Vector shell' : 'Photo shell'
  if (showPhoto) {
    r.className = model + ' photo'
    const img = document.createElement('img')
    img.className = 'chassis'
    img.src = elite ? '/elite.png' : '/ultimate.png'
    img.alt = 'Harmony ' + model
    img.draggable = false
    const wrap = document.createElement('div')
    wrap.className = 'lcd-wrap'
    const lcd = document.createElement('canvas')
    lcd.width = 240
    lcd.height = 320
    lcd.id = 'lcd'
    lcd.setAttribute('aria-label', 'Remote touchscreen')
    wrap.append(lcd)
    const defs = elite ? ELITE_BUTTONS : ULTIMATE_BUTTONS
    const size = elite ? ELITE_SIZE : ULTIMATE_SIZE
    r.replaceChildren(img, wrap, ...defs.map((d) => hitButton(d, size)))
    stamp = null
    resize()
    return
  }
  const media =
    row([
      ['Rewind', '◀◀'],
      ['Play', '▶'],
      ['Forward', '▶▶'],
    ]) +
    row([
      ['Record', '●'],
      ['Pause', 'Ⅱ'],
      ['Stop', '■'],
    ])
  const caps = row(
    elite
      ? ['Activities', 'Devices']
      : [
          ['Star', '★'],
          ['Home', '⌂'],
        ],
    'cap',
  )
  const lcd =
    '<div class="lcd-wrap"><canvas width="240" height="320" id="lcd" aria-label="Remote touchscreen"></canvas></div>'
  r.className = model
  $('remote').innerHTML =
    '<div class="row top">' +
    button('Power', 'OFF') +
    'HARMONY</div>' +
    (elite ? lcd + caps + media : media + caps + lcd + '<br>') +
    row(['Exit', 'Menu']) +
    '<div class="pad"><div>' +
    button('VolumeUp', '＋') +
    'VOL' +
    button('VolumeDown', '−') +
    '</div>' +
    '<div class="ring">' +
    button('Up', '▲') +
    button('Left', '◀') +
    button('OK') +
    button('Right', '▶') +
    button('Down', '▼') +
    '</div>' +
    '<div>' +
    button('ChannelUp', '＋') +
    'CH' +
    button('ChannelDown', '−') +
    '</div></div>' +
    row(['Mute', ['BackRF', '↶']]) +
    row(['DVR', 'Guide', 'Info']) +
    row(
      ['Red', 'Green', 'Yellow', 'Blue'].map((k, i) => [
        k,
        '<span style="color:' + ['#f16c63', '#7bce96', '#f4cd6e', '#75b3ff'][i] + '">━━</span>',
      ]),
      'colors',
    ) +
    (elite
      ? row(['Light', ['RockerUp', '＋'], 'Plug']) +
        row([
          ['LightOff', 'Off'],
          ['RockerDown', '−'],
          ['PlugOff', 'Off'],
        ])
      : '')
  stamp = null
  resize()
}
function resize() {
  const r = $('remote')
  r.classList.toggle('zoom', scale === 'zoom')
  r.classList.toggle('native', scale === 'native')
  const ratio =
    scale === 'fit'
      ? Math.min(
          1,
          ($('stage').clientHeight - 52) / (r.offsetHeight || 1),
          ($('stage').clientWidth - 24) / (r.offsetWidth || 1),
        )
      : 1
  r.style.transform = 'scale(' + ratio + ')'
  $('unit').style.width = r.offsetWidth * ratio + 'px'
  $('unit').style.height = r.offsetHeight * ratio + 'px'
}
function point(e) {
  const b = $('lcd').getBoundingClientRect()
  return {
    x: Math.max(0, Math.min(239, Math.floor(((e.clientX - b.left) * 240) / b.width))),
    y: Math.max(0, Math.min(319, Math.floor(((e.clientY - b.top) * 320) / b.height))),
  }
}
$('remote').onpointerdown = (e) => {
  if (pointer || e.button !== 0) return
  const k = e.target.closest('button')?.dataset.key
  if (!k && e.target !== $('lcd')) return
  e.preventDefault()
  pointer = { id: e.pointerId, key: k }
  $('remote').setPointerCapture(e.pointerId)
  input(k ? { type: 'key_down', key: k } : { type: 'down', ...point(e) })
}
$('remote').onpointermove = (e) => {
  if (pointer?.id === e.pointerId && !pointer.key) input({ type: 'move', ...point(e) })
}
$('remote').onpointerup = (e) => {
  if (pointer?.id !== e.pointerId) return
  input(pointer.key ? { type: 'key_up', key: pointer.key } : { type: 'up', ...point(e) })
  pointer = null
}
function release() {
  pointer = null
  action('release')
}
$('remote').onpointercancel = release
window.onblur = release
window.onpagehide = () => api('release').catch(() => {})
window.onkeydown = (e) => {
  if (e.repeat || e.altKey || e.ctrlKey || e.metaKey || !state || e.target.tagName === 'SELECT') return
  const elite = state.model === 'Elite'
  const k = {
    Escape: 'Back',
    a: elite ? 'Activities' : 'Star',
    d: elite ? 'Devices' : 'Home',
    ArrowUp: 'Up',
    ArrowLeft: 'Left',
    ArrowRight: 'Right',
    ArrowDown: 'Down',
  }[e.key]
  if (k) {
    e.preventDefault()
    key(k)
  }
}
function fields(el, items) {
  $(el).replaceChildren(
    ...Object.entries(items).map(([k, v]) => {
      const d = document.createElement('div'),
        em = document.createElement('em')
      em.textContent = v
      d.append(k, em)
      return d
    }),
  )
}
function display(s, events) {
  $('sid').textContent = s.session_id
  $('clock').textContent = (s.ms / 1000).toFixed(3) + ' s'
  const paused = s.clock_mode === 'manual'
  $('mode').textContent = paused ? '▶ Run' : 'Ⅱ Pause'
  $('step').disabled = $('settle').disabled = !paused
  $('sleep').textContent = s.light ? 'Sleep' : 'Wake'
  for (const b of document.querySelectorAll('[data-key]'))
    b.classList.toggle('active', s.keys.includes(b.dataset.key))
  fields('info', {
    Build: s.build_id,
    View: s.view,
    Activity: ACTIVITY_NAMES[s.fixture]?.[s.activity] ?? (s.activity || 'None'),
    'Frame / revision': s.frame + ' / ' + s.revision,
    Motion: s.transition ? 'Slide · ' + s.motion_ms + ' ms' : s.scrolling ? 'Scroll' : 'Still',
    'Scroll offset': s.scroll_px + ' px',
    Selection: s.confirm >= 0 ? 'Confirm ' + s.confirm : s.selected,
    Pressed: s.contact?.target ?? (s.keys.join(' + ') || '—'),
    Display: Math.round(100 * s.light) + '%',
  })
  const home = { 'Scripted Hub': s.connected ? 'Connected' : 'Offline' }
  for (const [i, name] of ['Denon AVR-X1800H', 'Studio receiver', 'Cinema display', 'Apple TV'].entries()) {
    const u = s.equipment[i + 101]
    home[name] =
      (u.power ? 'On' : 'Off') +
      ' · ' +
      (i === 3 ? u.transport : (u.input ?? 'Unknown input')) +
      (i < 2 ? ' · ' + (u.mute ? 'Mute' : 'Vol ' + u.volume) : '')
  }
  fields('home', home)
  $('log').replaceChildren(
    ...events.reverse().map((e) => {
      const d = document.createElement('div'),
        t = document.createElement('time'),
        label = document.createElement('em')
      t.textContent = (e.ms / 1000).toFixed(3)
      label.textContent =
        e.kind === 'input'
          ? e.type + ' ' + (e.key ?? [e.x, e.y].join(', '))
          : e.kind + ' ' + (e.label || e.id || '')
      d.append(t, label)
      return d
    }),
  )
}
async function watch() {
  if (busy) return
  busy = true
  try {
    const wanted = id
    const r = await api('watch', { session_id: id, stamp })
    if (wanted !== id) return
    if (r.photos) photos = r.photos
    if (r.builds) {
      const bj = JSON.stringify(r.builds)
      if (bj !== lastBuilds) {
        lastBuilds = bj
        knownBuilds = r.builds
        const curBuild = $('build').value
        const curOther = $('other').value
        $('build').replaceChildren(
          ...r.builds.map((b) => new Option(b.id + ' · ' + b.commit.slice(0, 8), b.id)),
        )
        $('other').replaceChildren(
          ...r.builds.map((b) => new Option(b.id + ' · ' + b.commit.slice(0, 8), b.id)),
        )
        if (r.builds.some((b) => b.id === curBuild)) $('build').value = curBuild
        if (r.builds.some((b) => b.id === curOther)) $('other').value = curOther
        if (typeof listThemes === 'function') listThemes()
      }
    }
    if (JSON.stringify(r.sessions) !== lastList) {
      lastList = JSON.stringify(r.sessions)
      $('sessions').replaceChildren(
        ...r.sessions.map((x) => new Option(x.model + ' · ' + x.id.slice(0, 8), x.id)),
      )
    }
    const s = r.state
    $('remote').hidden = !s
    if (!s) {
      $('sid').textContent = 'Start a new session'
      for (const k of ['home', 'info', 'log', 'clock']) $(k).replaceChildren()
      state = id = stamp = null
      return
    }
    id = s.session_id
    $('sessions').value = id
    if (s.model !== state?.model || !$('lcd')) shell(s.model)
    state = s
    display(s, r.events)
    if (r.png) {
      const img = new Image()
      img.src = 'data:image/png;base64,' + r.png
      await img.decode()
      $('lcd').getContext('2d').drawImage(img, 0, 0)
      stamp = r.stamp
      $('lcd').dataset.stamp = stamp
    }
  } catch (e) {
    message(e)
  } finally {
    busy = false
  }
}
$('sessions').onchange = (e) => select(e.target.value)
$('create').onclick = () =>
  action(
    'start',
    {
      build_id: $('build').value,
      model: $('model').value,
      fixture: $('fixture').value,
      clock_mode: 'realtime',
      options: { theme: $('theme').value, font: $('font').value, layout: $('layout').value },
    },
    (s) => select(s.session_id),
  )
$('shell-mode').onclick = () => {
  usePhoto = !usePhoto
  if (state) shell(state.model)
}
$('mode').onclick = () =>
  action('inject', { change: { clock_mode: state.clock_mode === 'manual' ? 'realtime' : 'manual' } })
$('sleep').onclick = () => action('inject', { change: { screen: !state.light } })
$('step').onclick = () => action('advance', { frames: 1 })
$('settle').onclick = () => action('advance', { until: 'idle', budget_ms: 5000 })
$('back').onclick = () => key('Back')
$('reset').onclick = () => action('reset', {}, () => (stamp = null))
$('close').onclick = () => action('close')
$('save').onclick = () =>
  action('capture', {}, (s) => {
    const link = document.createElement('a')
    link.download = 'lcd-' + s.frame + '.png'
    link.href = 'data:image/png;base64,' + s.png
    link.click()
  })
for (const b of document.querySelectorAll('[data-scale]'))
  b.onclick = () => {
    document.querySelector('.on').classList.remove('on')
    b.classList.add('on')
    scale = b.dataset.scale
    resize()
  }
window.onresize = resize
const catalog = await api('catalog')
knownBuilds = catalog.builds
$('build').replaceChildren(
  ...catalog.builds.map((b) => new Option(b.id + ' · ' + b.commit.slice(0, 8), b.id)),
)
await watch()
$('build').value = state?.build_id ?? catalog.builds.at(-1).id
function listThemes() {
  const current = $('theme').value
  const entry = knownBuilds.find((b) => b.id === $('build').value) ?? catalog.builds.find((b) => b.id === $('build').value)
  if (!entry) return
  const themes = entry.themes ?? ['dark', 'light', 'colourful']
  $('theme').replaceChildren(...themes.map((name) => new Option(name[0].toUpperCase() + name.slice(1), name)))
  if (themes.includes(current)) $('theme').value = current
}
$('build').addEventListener('change', listThemes)
listThemes()
$('other').replaceChildren(
  ...catalog.builds.map((b) => new Option(b.id + ' · ' + b.commit.slice(0, 8), b.id)),
)
$('mark').replaceChildren(...catalog.scenarios['apple-v1'].map((k) => new Option(k, k)))
$('compare').onclick = () =>
  action(
    'compare',
    { scenario_id: 'apple-v1', other_build_id: $('other').value, checkpoints: [$('mark').value] },
    (r) => {
      const c = r.checkpoints[0]
      $('delta').textContent =
        state.build_id +
        '  /  ' +
        $('other').value +
        '  /  ' +
        c.changed_pixels +
        ' changed pixels · ' +
        (c.first_event_difference ? 'Events differ' : 'Events match')
      $('panels').src = 'data:image/png;base64,' + r.png
      $('diff').showModal()
    },
  )
setInterval(watch, 32)
