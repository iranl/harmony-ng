const $ = (id) => document.getElementById(id)
const token = location.hash.slice(1),
  client = crypto.randomUUID()
let state,
  id,
  stamp,
  scale = 'fit',
  busy = false,
  lastList = '',
  queue = Promise.resolve(),
  pointer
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
function shell(model) {
  const elite = model === 'Elite'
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
  const lcd = '<canvas width="240" height="320" id="lcd" aria-label="Remote touchscreen"></canvas>'
  $('remote').className = model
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
  resize()
}
function resize() {
  const r = $('remote')
  r.classList.toggle('zoom', scale === 'zoom')
  const ratio =
    scale === 'fit'
      ? Math.min(
          1,
          ($('stage').clientHeight - 52) / r.offsetHeight,
          ($('stage').clientWidth - 24) / r.offsetWidth,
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
    Activity: ['None', 'Apple TV', 'Shield TV', 'DVR', 'Sonos Lounge', 'DAB Radio'][s.activity] ?? 'None',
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
    if (s.model !== state?.model) shell(s.model)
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
      clock_mode: 'realtime',
      options: { theme: $('theme').value, font: $('font').value },
    },
    (s) => select(s.session_id),
  )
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
$('build').replaceChildren(
  ...catalog.builds.map((b) => new Option(b.id + ' · ' + b.commit.slice(0, 8), b.id)),
)
await watch()
$('build').value = state?.build_id ?? catalog.builds.at(-1).id
function listThemes() {
  const current = $('theme').value
  const { themes } = catalog.builds.find((b) => b.id === $('build').value)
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
