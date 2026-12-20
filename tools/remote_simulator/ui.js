const $ = (id) => document.getElementById(id)
const token = location.hash.slice(1),
  client = crypto.randomUUID()
let state,
  id,
  stamp,
  scale = 'fit',
  usePhoto = true,
  photos = { Elite: false, Ultimate: false },
  compact = false,
  overlayOn = false,
  overlayData = null,
  overlayStamp = null,
  hoverPt = null,
  busy = false,
  lastList = '',
  lastBuilds = '',
  knownBuilds = [],
  knownSessions = [],
  bookmarks = [],
  diffData = null,
  diffMode = 'triptych',
  diffZoom = false,
  stripPngB64 = null,
  agentPin = null,
  pinDrag = null,
  inboxPending = 0,
  queue = Promise.resolve(),
  pointer
const heldKeys = new Map()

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
const REGION_COLORS = {
  header: '#4ecdc4',
  footer: '#4ecdc4',
  heading: '#ffd166',
  activity: '#85e0ce',
  hero_device: '#f7b267',
  card_device: '#f7b267',
  command: '#74c0fc',
  device_row: '#b197fc',
  device_cmd: '#74c0fc',
  numpad: '#69db7c',
  favorite: '#ffa8a8',
  setting: '#ffd43b',
  pair_action: '#ff6b6b',
  menu: '#66d9e8',
  help: '#66d9e8',
  sleep: '#66d9e8',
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
  $('error').textContent = e.message ?? String(e)
}
function action(op, args = {}, after) {
  const session_id = id
  queue = queue
    .then(async () => {
      $('error').textContent = ''
      const data = await api(op, op === 'start' || op === 'release' || op === 'prune_sessions' ? args : { session_id, ...args })
      after?.(data)
    })
    .catch(message)
}
const input = (events) => action('input', { events })
const key = (k) => input({ type: 'key', key: k })
function select(next) {
  releaseAllKeys()
  action('release')
  pointer = null
  id = next
  stamp = null
  overlayStamp = null
  overlayData = null
}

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
const button = (k, label = k) => '<button title="' + k + '" data-key="' + k + '">' + label + '</button>'
const row = (keys, cls = '') =>
  '<div class="row ' +
  cls +
  '">' +
  keys.map((k) => (Array.isArray(k) ? button(...k) : button(k))).join('') +
  '</div>'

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
    const overlay = document.createElement('canvas')
    overlay.width = 240
    overlay.height = 320
    overlay.id = 'overlay'
    wrap.append(lcd, overlay)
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
    '<div class="lcd-wrap"><canvas width="240" height="320" id="lcd" aria-label="Remote touchscreen"></canvas><canvas width="240" height="320" id="overlay"></canvas></div>'
  r.className = model
  r.innerHTML =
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

function setScale(next) {
  scale = next
  for (const b of document.querySelectorAll('[data-scale]')) {
    b.classList.toggle('on', b.dataset.scale === scale)
  }
  resize()
}

function resize() {
  const r = $('remote')
  if (!r) return
  const lcdOnly = scale === '1x' || scale === '2x' || scale === '3x'
  r.classList.toggle('lcd-only', lcdOnly)
  r.classList.remove('scale-1', 'scale-2', 'scale-3')
  let ratio = 1
  if (lcdOnly) {
    r.classList.add('scale-' + scale[0])
    r.style.transform = 'none'
    $('unit').style.width = r.offsetWidth + 'px'
    $('unit').style.height = r.offsetHeight + 'px'
  } else {
    ratio = Math.min(
      1,
      Math.max(0.2, ($('stage').clientHeight - 28) / (r.offsetHeight || 1)),
      Math.max(0.2, ($('stage').clientWidth - 24) / (r.offsetWidth || 1)),
    )
    r.style.transform = 'scale(' + ratio + ')'
    $('unit').style.width = Math.round(r.offsetWidth * ratio) + 'px'
    $('unit').style.height = Math.round(r.offsetHeight * ratio) + 'px'
  }
}

function toggleCompact() {
  compact = !compact
  document.body.classList.toggle('compact', compact)
  $('compact').classList.toggle('on', compact)
  if (compact && scale === 'fit') setScale(window.innerHeight >= 740 && window.innerWidth >= 520 ? '2x' : '1x')
  else resize()
}

function point(e) {
  const b = $('lcd').getBoundingClientRect()
  return {
    x: Math.max(0, Math.min(239, Math.floor(((e.clientX - b.left) * 240) / b.width))),
    y: Math.max(0, Math.min(319, Math.floor(((e.clientY - b.top) * 320) / b.height))),
  }
}

function drawOverlay() {
  const cv = $('overlay')
  if (!cv) return
  const ctx = cv.getContext('2d')
  ctx.clearRect(0, 0, 240, 320)
  if (overlayOn && overlayData) {
    ctx.font = '8px ui-monospace, Consolas, monospace'
    ctx.textBaseline = 'top'
    for (const r of overlayData.regions ?? []) {
      const hovered =
        hoverPt && hoverPt.x >= r.x && hoverPt.x < r.x + r.w && hoverPt.y >= r.y && hoverPt.y < r.y + r.h
      const color = REGION_COLORS[r.kind] ?? '#85e0ce'
      ctx.strokeStyle = color
      ctx.lineWidth = hovered ? 2 : 1
      ctx.fillStyle = hovered ? color + '44' : color + '1a'
      ctx.fillRect(r.x, r.y, r.w, r.h)
      ctx.strokeRect(r.x + 0.5, r.y + 0.5, Math.max(0, r.w - 1), Math.max(0, r.h - 1))
      if (r.h >= 14 && r.w >= 26) {
        const tag = `${r.kind}#${r.index}`
        const tw = Math.min(r.w - 2, ctx.measureText(tag).width + 4)
        ctx.fillStyle = 'rgba(10,14,20,0.78)'
        ctx.fillRect(r.x + 1, r.y + 1, tw, 9)
        ctx.fillStyle = color
        ctx.fillText(tag, r.x + 2, r.y + 1)
      }
    }
    if (hoverPt) {
      ctx.strokeStyle = 'rgba(255,255,255,0.5)'
      ctx.lineWidth = 1
      ctx.beginPath()
      ctx.moveTo(hoverPt.x + 0.5, 0)
      ctx.lineTo(hoverPt.x + 0.5, 320)
      ctx.moveTo(0, hoverPt.y + 0.5)
      ctx.lineTo(240, hoverPt.y + 0.5)
      ctx.stroke()
    }
  }
  const activeBox = pinDrag
    ? {
        x: Math.min(pinDrag.x0, pinDrag.x1),
        y: Math.min(pinDrag.y0, pinDrag.y1),
        w: Math.max(1, Math.abs(pinDrag.x1 - pinDrag.x0) + 1),
        h: Math.max(1, Math.abs(pinDrag.y1 - pinDrag.y0) + 1),
      }
    : agentPin
  if (activeBox) {
    ctx.strokeStyle = '#ffb703'
    ctx.fillStyle = 'rgba(255, 183, 3, 0.16)'
    ctx.lineWidth = 1.5
    ctx.fillRect(activeBox.x, activeBox.y, activeBox.w, activeBox.h)
    ctx.strokeRect(activeBox.x + 0.5, activeBox.y + 0.5, Math.max(1, activeBox.w - 1), Math.max(1, activeBox.h - 1))
  }
}

function updatePinBadge() {
  if (!agentPin) {
    $('agent-pin').textContent = 'Pin: none'
    $('agent-pin-clear').hidden = true
  } else {
    $('agent-pin').textContent = `Pin: (${agentPin.x},${agentPin.y} ${agentPin.w}×${agentPin.h})`
    $('agent-pin-clear').hidden = false
  }
  drawOverlay()
}

function submitToAgent() {
  if (!id) return
  const note = $('agent-note').value.trim()
  action(
    'submit_agent',
    { note, selection: agentPin, include_overlay: overlayOn },
    async (r) => {
      inboxPending = r.pending_count ?? inboxPending + 1
      $('send-agent').textContent = inboxPending > 0 ? `Send to Agent · ${inboxPending}` : 'Send to Agent'
      let copied = false
      try {
        await navigator.clipboard.writeText(r.prompt_snippet)
        copied = true
      } catch {}
      $('hud').textContent = `✓ Sent ${r.id} → builds/agent_inbox/latest.png${copied ? ' (prompt copied)' : ''}`
      $('agent-note').value = ''
    },
  )
}

async function copyLcdPng() {
  const lcd = $('lcd')
  if (!lcd) return
  const off = document.createElement('canvas')
  off.width = 480
  off.height = 640
  const ctx = off.getContext('2d')
  ctx.imageSmoothingEnabled = false
  ctx.drawImage(lcd, 0, 0, 480, 640)
  if ((overlayOn || agentPin) && $('overlay')) ctx.drawImage($('overlay'), 0, 0, 480, 640)
  try {
    const blob = await new Promise((res) => off.toBlob(res, 'image/png'))
    if (navigator.clipboard?.write && window.ClipboardItem && blob) {
      await navigator.clipboard.write([new ClipboardItem({ 'image/png': blob })])
      $('hud').textContent = '✓ Copied 2× LCD PNG to clipboard (paste into agent chat)'
      return
    }
  } catch {}
  const link = document.createElement('a')
  link.download = 'lcd-2x-' + (state?.frame ?? 0) + '.png'
  link.href = off.toDataURL('image/png')
  link.click()
  $('hud').textContent = 'Downloaded 2× LCD PNG (clipboard image blocked in this context)'
}

function updateHud(pt) {
  if (!pt || !$('lcd')) {
    $('hud').textContent = 'Hover LCD to inspect coordinates, RGB565 & firmware target'
    return
  }
  const lcdCtx = $('lcd').getContext('2d')
  const [r, g, b] = lcdCtx.getImageData(pt.x, pt.y, 1, 1).data
  const rgb565 = ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3)
  const hex565 = '0x' + rgb565.toString(16).padStart(4, '0').toUpperCase()
  const hex8 = '#' + [r, g, b].map((v) => v.toString(16).padStart(2, '0')).join('').toUpperCase()
  const hit = overlayData?.regions?.find((rg) => pt.x >= rg.x && pt.x < rg.x + rg.w && pt.y >= rg.y && pt.y < rg.y + rg.h)
  const target = hit
    ? `${hit.kind}#${hit.index} "${hit.label}" → ${hit.dispatch} [${hit.x},${hit.y} ${hit.w}×${hit.h}]`
    : overlayData?.screen_on === false
      ? 'wake_only'
      : 'Dead zone → none'
  $('hud').textContent = `LCD (${pt.x},${pt.y}) · ${hex565} (${hex8}) · ${target}`
}

async function refreshOverlay() {
  if (!overlayOn || !id || !stamp || overlayStamp === stamp) return
  try {
    overlayStamp = stamp
    overlayData = await api('probe', { session_id: id })
    drawOverlay()
    if (hoverPt) updateHud(hoverPt)
  } catch {}
}

$('remote').onpointerdown = (e) => {
  if (pointer || e.button !== 0) return
  if (e.target === $('lcd') && (e.altKey || e.shiftKey)) {
    e.preventDefault()
    const pt = point(e)
    pinDrag = { id: e.pointerId, x0: pt.x, y0: pt.y, x1: pt.x, y1: pt.y }
    $('remote').setPointerCapture(e.pointerId)
    drawOverlay()
    return
  }
  const k = e.target.closest('button')?.dataset.key
  if (!k && e.target !== $('lcd')) return
  e.preventDefault()
  pointer = { id: e.pointerId, key: k }
  $('remote').setPointerCapture(e.pointerId)
  input(k ? { type: 'key_down', key: k } : { type: 'down', ...point(e) })
}
$('remote').onpointermove = (e) => {
  if (pinDrag?.id === e.pointerId) {
    const pt = point(e)
    pinDrag.x1 = pt.x
    pinDrag.y1 = pt.y
    drawOverlay()
    return
  }
  if (e.target === $('lcd') || (pointer?.id === e.pointerId && !pointer.key)) {
    const pt = point(e)
    hoverPt = pt
    if (!overlayData && id && overlayOn) refreshOverlay()
    updateHud(pt)
    if (overlayOn) drawOverlay()
  }
  if (pointer?.id === e.pointerId && !pointer.key) input({ type: 'move', ...point(e) })
}
$('remote').onpointerleave = () => {
  hoverPt = null
  if (overlayOn || agentPin) drawOverlay()
}
$('remote').onpointerup = (e) => {
  if (pinDrag?.id === e.pointerId) {
    agentPin = {
      x: Math.min(pinDrag.x0, pinDrag.x1),
      y: Math.min(pinDrag.y0, pinDrag.y1),
      w: Math.max(1, Math.abs(pinDrag.x1 - pinDrag.x0) + 1),
      h: Math.max(1, Math.abs(pinDrag.y1 - pinDrag.y0) + 1),
    }
    pinDrag = null
    $('agent-bar').hidden = false
    updatePinBadge()
    $('hud').textContent = `Pinned (${agentPin.x},${agentPin.y} ${agentPin.w}×${agentPin.h}) · Press S or Enter to send to agent`
    return
  }
  if (pointer?.id !== e.pointerId) return
  input(pointer.key ? { type: 'key_up', key: pointer.key } : { type: 'up', ...point(e) })
  pointer = null
}
function releaseAllKeys() {
  for (const [, rk] of heldKeys) input({ type: 'key_up', key: rk })
  heldKeys.clear()
}
function release() {
  pointer = null
  releaseAllKeys()
  action('release')
}
$('remote').onpointercancel = release
window.onblur = release
window.onpagehide = () => api('release').catch(() => {})

// Focus-safe keyboard shortcuts.
function isEditableFocus(e) {
  const el = e.target
  if (!el || !el.tagName) return false
  const tag = el.tagName.toUpperCase()
  if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || el.isContentEditable) return true
  const openDialog = document.querySelector('dialog[open]')
  if (openDialog && openDialog.id !== 'shortcuts') return true
  return false
}
function isButtonFocus(e) {
  const tag = e.target?.tagName?.toUpperCase()
  return tag === 'BUTTON' || tag === 'SUMMARY' || tag === 'A'
}
function hwKeyFor(e, elite) {
  if (e.key === 'ArrowUp') return 'Up'
  if (e.key === 'ArrowDown') return 'Down'
  if (e.key === 'ArrowLeft') return 'Left'
  if (e.key === 'ArrowRight') return 'Right'
  if (e.key === 'Enter' && !isButtonFocus(e)) return 'OK'
  if (e.key === 'Backspace') return 'BackRF'
  const lower = e.key.toLowerCase()
  const map = {
    a: elite ? 'Activities' : 'Star',
    d: elite ? 'Devices' : 'Home',
    m: 'Menu',
    e: 'Exit',
    i: 'Info',
    g: 'Guide',
    '=': 'VolumeUp',
    '+': 'VolumeUp',
    '-': 'VolumeDown',
    u: 'Mute',
    ']': 'ChannelUp',
    '[': 'ChannelDown',
    p: 'Play',
    k: 'Pause',
    x: 'Stop',
  }
  return map[lower] ?? null
}

window.addEventListener('keydown', (e) => {
  if (e.key === 'Escape') {
    const dlg = document.querySelector('dialog[open]')
    if (dlg) {
      dlg.close()
      e.preventDefault()
      return
    }
    if (state) {
      e.preventDefault()
      key('Back')
    }
    return
  }
  if (e.altKey || e.ctrlKey || e.metaKey || isEditableFocus(e)) return
  if (e.key === '?') {
    e.preventDefault()
    if ($('shortcuts').open) $('shortcuts').close()
    else $('shortcuts').showModal()
    return
  }
  if (e.repeat || !state) return
  const lower = e.key.toLowerCase()
  if (e.key === ' ' && !isButtonFocus(e)) {
    e.preventDefault()
    $('mode').click()
    return
  }
  if (e.key === '.') {
    e.preventDefault()
    if (state.clock_mode !== 'manual') {
      action('inject', { change: { clock_mode: 'manual' } }, () => action('advance', { frames: 1 }))
    } else action('advance', { frames: 1 })
    return
  }
  if (e.key === ';') {
    e.preventDefault()
    action('advance', { until: 'idle', budget_ms: 5000 })
    return
  }
  if (lower === 'c') {
    e.preventDefault()
    $('save').click()
    return
  }
  if (lower === 's') {
    e.preventDefault()
    if (e.shiftKey) {
      $('agent-bar').hidden = false
      $('agent-note').focus()
    } else submitToAgent()
    return
  }
  if (lower === 'y') {
    e.preventDefault()
    copyLcdPng()
    return
  }
  if (lower === 'o') {
    e.preventDefault()
    $('overlay-toggle').click()
    return
  }
  if (lower === 'z') {
    e.preventDefault()
    toggleCompact()
    return
  }
  if (lower === 'f' || e.key === '1' || e.key === '2' || e.key === '3') {
    e.preventDefault()
    setScale(lower === 'f' ? 'fit' : e.key + 'x')
    return
  }
  const rk = hwKeyFor(e, state.model === 'Elite')
  if (rk) {
    e.preventDefault()
    heldKeys.set(e.code, rk)
    input({ type: 'key_down', key: rk })
  }
})
window.addEventListener('keyup', (e) => {
  const rk = heldKeys.get(e.code)
  if (!rk) return
  heldKeys.delete(e.code)
  input({ type: 'key_up', key: rk })
})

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
  const meta = knownSessions.find((x) => x.id === s.session_id)
  $('pin').textContent = meta?.pinned ? 'Unpin' : 'Pin'
  for (const b of document.querySelectorAll('[data-key]'))
    b.classList.toggle('active', s.keys.includes(b.dataset.key))
  const names = ACTIVITY_NAMES[s.fixture] ?? ACTIVITY_NAMES.five
  fields('info', {
    Build: s.build_id,
    Fixture: s.fixture ?? 'five',
    Theme: s.theme ?? '—',
    View: s.view,
    Activity: names[s.activity] ?? (s.activity || 'None'),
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
    if (!u) continue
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
function syncBuilds(builds) {
  if (!builds) return
  const k = JSON.stringify(builds.map((b) => b.id))
  if (k === lastBuilds) return
  lastBuilds = k
  knownBuilds = builds
  const prevBuild = $('build').value
  const prevOther = $('other').value
  $('build').replaceChildren(...builds.map((b) => new Option(b.id + ' · ' + b.commit.slice(0, 8), b.id)))
  $('other').replaceChildren(...builds.map((b) => new Option(b.id + ' · ' + b.commit.slice(0, 8), b.id)))
  if (builds.some((b) => b.id === prevBuild)) $('build').value = prevBuild
  else if (state && builds.some((b) => b.id === state.build_id)) $('build').value = state.build_id
  if (builds.some((b) => b.id === prevOther)) $('other').value = prevOther
  listThemes()
}
function listThemes() {
  const current = $('theme').value
  const entry = knownBuilds.find((b) => b.id === $('build').value) ?? knownBuilds[0]
  if (!entry) return
  const themes = entry.themes
  $('theme').replaceChildren(...themes.map((name) => new Option(name[0].toUpperCase() + name.slice(1), name)))
  if (themes.includes(current)) $('theme').value = current
}
function renderBookmarks() {
  const prev = $('bm-list').value
  $('bm-list').replaceChildren(...bookmarks.map((b, i) => new Option(b.name, String(i))))
  if (prev && bookmarks[Number(prev)]) $('bm-list').value = prev
}
function loadLocalBookmarks(starters) {
  let saved = []
  try {
    saved = JSON.parse(localStorage.getItem('hng_sim_bookmarks_v1') || '[]')
    if (!Array.isArray(saved)) saved = []
  } catch {}
  bookmarks = [...(starters ?? []), ...saved]
  renderBookmarks()
}
function saveLocalBookmark(bm) {
  let saved = []
  try {
    saved = JSON.parse(localStorage.getItem('hng_sim_bookmarks_v1') || '[]')
    if (!Array.isArray(saved)) saved = []
  } catch {}
  saved.unshift(bm)
  saved = saved.slice(0, 20)
  try {
    localStorage.setItem('hng_sim_bookmarks_v1', JSON.stringify(saved))
  } catch {}
  bookmarks.push(bm)
  renderBookmarks()
  $('bm-list').value = String(bookmarks.length - 1)
}

async function watch() {
  if (busy) return
  busy = true
  try {
    const wanted = id
    const r = await api('watch', { session_id: id, stamp })
    if (wanted !== id) return
    if (r.photos) photos = r.photos
    syncBuilds(r.builds)
    if (typeof r.inbox_pending === 'number' && r.inbox_pending !== inboxPending) {
      inboxPending = r.inbox_pending
      $('send-agent').textContent = inboxPending > 0 ? `Send to Agent · ${inboxPending}` : 'Send to Agent'
    }
    knownSessions = r.sessions ?? []
    const sig = JSON.stringify(knownSessions)
    if (sig !== lastList) {
      lastList = sig
      $('sessions').replaceChildren(
        ...knownSessions.map((x) => {
          const pin = x.pinned ? '[PIN] ' : x.owner_kind === 'test' ? '[Test] ' : ''
          const tag = x.fixture === 'theatre' ? 'Theatre' : 'Five'
          return new Option(`${pin}${x.model} · ${tag} · ${x.build_id ?? ''} · ${x.id.slice(0, 6)}`, x.id)
        }),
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
      if (overlayOn) refreshOverlay()
    }
  } catch (e) {
    message(e)
  } finally {
    busy = false
  }
}

function renderDiffView() {
  if (!diffData) return
  for (const b of document.querySelectorAll('[data-dmode]')) b.classList.toggle('on', b.dataset.dmode === diffMode)
  $('diff-view').classList.toggle('zoomed', diffZoom)
  $('diff-zoom').classList.toggle('on', diffZoom)
  const isOnion = diffMode === 'onion'
  $('panels').hidden = isOnion
  $('onion-wrap').hidden = !isOnion
  if (isOnion) {
    $('onion-a').src = 'data:image/png;base64,' + diffData.a_png
    $('onion-b').src = 'data:image/png;base64,' + diffData.b_png
  } else {
    const src =
      diffMode === 'a'
        ? diffData.a_png
        : diffMode === 'b'
          ? diffData.b_png
          : diffMode === 'heatmap'
            ? diffData.heatmap_png
            : diffData.png
    $('panels').src = 'data:image/png;base64,' + src
    const baseW = diffMode === 'triptych' ? 720 : 240
    $('panels').style.width = (diffZoom ? baseW * 2 : baseW) + 'px'
  }
}

$('sessions').onchange = (e) => select(e.target.value)
$('pin').onclick = () => {
  const cur = knownSessions.find((x) => x.id === id)
  action('pin_session', { pinned: !cur?.pinned })
}
$('prune').onclick = () =>
  action('prune_sessions', { owner_only: false }, (r) => {
    $('bm-status').textContent = `Pruned ${r.closed_ids.length} test session(s), kept ${r.kept_ids.length}.`
  })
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
$('reset').onclick = () => action('reset', {}, () => (stamp = overlayStamp = null))
$('close').onclick = () => action('close')
$('compact').onclick = toggleCompact
$('overlay-toggle').onclick = () => {
  overlayOn = !overlayOn
  $('overlay-toggle').classList.toggle('on', overlayOn)
  if (overlayOn) {
    overlayStamp = null
    refreshOverlay()
  } else {
    drawOverlay()
  }
}
$('help-keys').onclick = () => $('shortcuts').showModal()
$('send-agent').onclick = submitToAgent
$('agent-send-now').onclick = submitToAgent
$('copy-png').onclick = copyLcdPng
$('note-toggle').onclick = () => {
  $('agent-bar').hidden = !$('agent-bar').hidden
  if (!$('agent-bar').hidden) $('agent-note').focus()
}
$('agent-note').addEventListener('keydown', (e) => {
  if (e.key === 'Enter') {
    e.preventDefault()
    submitToAgent()
  }
})
$('agent-pin-clear').onclick = () => {
  agentPin = null
  updatePinBadge()
}
$('agent-clear-inbox').onclick = () =>
  action('agent_inbox', { action: 'clear' }, () => {
    inboxPending = 0
    $('send-agent').textContent = 'Send to Agent'
    $('hud').textContent = 'Agent inbox cleared.'
  })
$('save').onclick = () =>
  action('capture', {}, (s) => {
    const link = document.createElement('a')
    link.download = 'lcd-' + s.frame + '.png'
    link.href = 'data:image/png;base64,' + s.png
    link.click()
  })
for (const b of document.querySelectorAll('[data-scale]')) b.onclick = () => setScale(b.dataset.scale)
window.onresize = resize

$('bm-save').onclick = () =>
  action('bookmark_capture', {}, (r) => {
    saveLocalBookmark(r.bookmark)
    $('bm-status').textContent = 'Saved: ' + r.bookmark.name
  })
$('bm-restore').onclick = () => {
  const bm = bookmarks[Number($('bm-list').value)]
  if (!bm) return
  action('bookmark_apply', { bookmark: bm }, () => {
    stamp = overlayStamp = null
    $('bm-status').textContent = 'Restored: ' + bm.name
  })
}
$('bm-copy').onclick = () =>
  action('bookmark_capture', {}, async (r) => {
    const text = JSON.stringify(r.bookmark, null, 2)
    try {
      await navigator.clipboard.writeText(text)
      $('bm-status').textContent = 'Copied BookmarkV1 JSON.'
    } catch {
      $('bm-json').value = text
      $('bm-dialog').showModal()
    }
  })
$('bm-import').onclick = () => {
  $('bm-json').value = ''
  $('bm-dialog').showModal()
}
function applyImported(newSession) {
  try {
    const bm = JSON.parse($('bm-json').value)
    action('bookmark_apply', { bookmark: bm, new_session: newSession }, (r) => {
      $('bm-dialog').close()
      if (newSession && r.state?.session_id) select(r.state.session_id)
      stamp = overlayStamp = null
      $('bm-status').textContent = 'Applied: ' + r.bookmark.name
    })
  } catch (e) {
    message(e)
  }
}
$('bm-apply-json').onclick = () => applyImported(false)
$('bm-new-json').onclick = () => applyImported(true)

for (const b of document.querySelectorAll('[data-dmode]')) {
  b.onclick = () => {
    diffMode = b.dataset.dmode
    renderDiffView()
  }
}
$('diff-zoom').onclick = () => {
  diffZoom = !diffZoom
  renderDiffView()
}
$('strip-run').onclick = () =>
  action('transition_strip', { action: $('strip-action').value }, (r) => {
    stripPngB64 = r.png
    $('strip-title').textContent = `Transition strip · ${r.action} (${r.build_id})`
    $('strip-meta').textContent = `${r.frame_count} frames · ${r.duration_ms} ms · transient ghost: ${r.total_ghost_pixels} px`
    $('strip-img').src = 'data:image/png;base64,' + r.png
    $('strip').showModal()
  })
$('strip-download').onclick = () => {
  if (!stripPngB64) return
  const link = document.createElement('a')
  link.download = `transition-${$('strip-action').value}.png`
  link.href = 'data:image/png;base64,' + stripPngB64
  link.click()
}

const catalog = await api('catalog')
syncBuilds(catalog.builds)
const firstWatch = await api('watch', { session_id: null, stamp: null })
if (firstWatch.routes) {
  $('routes').replaceChildren(
    ...firstWatch.routes.map((rt) => {
      const btn = document.createElement('button')
      btn.textContent = rt.label
      btn.title = 'Navigate via real firmware inputs to ' + rt.label
      btn.onclick = () => action('route', { route: rt.id }, () => (stamp = overlayStamp = null))
      return btn
    }),
  )
}
if (firstWatch.transition_actions) {
  $('strip-action').replaceChildren(...firstWatch.transition_actions.map((a) => new Option(a, a)))
}
loadLocalBookmarks(firstWatch.starters)
await watch()
if (state) $('build').value = state.build_id
listThemes()
$('build').addEventListener('change', listThemes)
$('mark').replaceChildren(
  new Option('Current live view', '__live__'),
  ...catalog.scenarios['apple-v1'].map((k) => new Option('apple-v1 · ' + k, k)),
)
$('compare').onclick = () => {
  const src = $('mark').value
  const other = $('other').value
  if (src === '__live__') {
    action('compare_live', { other_build_id: other }, (r) => {
      diffData = r
      diffMode = 'triptych'
      $('diff-title').textContent = `Live compare: ${r.build_a} vs ${r.build_b}`
      $('delta').textContent = `${r.changed_pixels} changed (${r.pct_changed}%) · band-only: ${r.band_only_pixels} · structural: ${r.structural_pixels} · max Δ: ${r.max_delta}`
      renderDiffView()
      $('diff').showModal()
    })
  } else {
    action('compare', { scenario_id: 'apple-v1', other_build_id: other, checkpoints: [src] }, (r) => {
      const c = r.checkpoints[0]
      diffData = { png: r.png, a_png: r.png, b_png: r.png, heatmap_png: r.png }
      diffMode = 'triptych'
      $('diff-title').textContent = `apple-v1 (${src}): ${state.build_id} vs ${other}`
      $('delta').textContent = `${c.changed_pixels} changed pixels · ${c.first_event_difference ? 'Events differ' : 'Events match'}`
      renderDiffView()
      $('diff').showModal()
    })
  }
}
setInterval(watch, 32)
