// Line artwork on a shared 32-unit grid, including the thin transport glyphs.
const paths = {
  wifi: 'M3 11q13-12 26 0M7 16q9-9 18 0M11 21q5-5 10 0 M15 26h2',
  timer: 'M29 16a13 13 0 1 1-26 0 13 13 0 1 1 26 0M16 8v9l6 3',
  sliders: 'M4 9h6m6 0h12M4 23h12m6 0h6M16 9a3 3 0 1 1-6 0 3 3 0 1 1 6 0M22 23a3 3 0 1 1-6 0 3 3 0 1 1 6 0',
  info: 'M29 16a13 13 0 1 1-26 0 13 13 0 1 1 26 0 M16 10v1m0 4v7',
  download: 'M16 3v17m-7-7 7 7 7-7M5 21v6h22v-6',
  cube: 'M16 2l13 7v14l-13 7-13-7V9zM3 9l13 7 13-7M16 16v14',
  stream: 'M12 9l12 7-12 7z M29 16a13 13 0 1 1-26 0 13 13 0 1 1 26 0',
  music:
    'M10 23V8l17-4v16M10 13l17-4M10 23a4 3.5-15 1 1-8 2 4 3.5-15 1 1 8-2M27 20a4 3.5-15 1 1-8 2 4 3.5-15 1 1 8-2',
  tv: 'M2 5h28v18H2z M16 23v4 M10 28q6-2 12 0',
  pc: 'M2 5h28v18H2z M16 23v4 M10 28h12 M6 9h20v10H6z M9 12l3 2-3 2',
  movie:
    'M3 3h22v12 M3 3v24h10 M8 3v24 M3 8h5M3 14h5M3 20h5 M11 6h11v7H11z M11 16h5v6h-5z M30 23a7 7 0 1 1-14 0 7 7 0 1 1 14 0 M21 19.5l5 3.5-5 3.5z',
  box: 'M2 17h28v8H2z M5 20h12v2H5z M24 21h2 M6 25v2m20-2v2',
  dish: 'M2 19h28v7H2z M6 22h12 M24 22h2 M16 19l3-6 M12 4q-3 11 10 9z M17 8l5-4 M22 7q3 0 3 4 M23 3q6 1 6 7',
  cast: 'M3 14V6h26v19H17 M3 18a10 10 0 0 1 10 10 M3 22a6 6 0 0 1 6 6 M3 26v2h2z',
  sound: 'M8 2h16v28H8z M18 8a2 2 0 1 1-4 0 2 2 0 1 1 4 0 M21 20a5 5 0 1 1-10 0 5 5 0 1 1 10 0',
  power: 'M16 2v14 M11 6a12 12 0 1 0 10 0',
  menu: 'M4 7h24M4 16h24M4 25h24',
  close: 'M9 9l14 14M9 23L23 9',
  edit: 'M3 29l2-8L23 3l6 6-18 18z M18 8l6 6 M5 21l6 6',
  up: 'M6 21l10-10 10 10',
  down: 'M6 11l10 10 10-10',
  left: 'M21 6L11 16l10 10',
  right: 'M11 6l10 10-10 10',
  home: 'M4 15L16 5l12 10 M8 12v14h6v-7h4v7h6V12',
  back: 'M3 15l5 5 5-5 M8 20a10 10 0 1 1 14 5',
  devices: 'M4 9h18v13H4z M9 26h8 M13 22v4 M16 5l-4 4 4 4 M21 20h9v7h-9z',
  help: 'M9 9a7 7 0 1 1 11 6q-4 3-4 7 M16 27v1',
  touch: 'M12 17V5a2 2 0 0 1 4 0v10-3q1-3 4-1v4-2q2-3 4 0v3q4-3 4 2l-3 11H13L4 18q-1-5 4-2l4 4z',
  star: 'M16 2l4 10h11l-9 7 3 11-9-7-9 7 3-11-9-7h11z',
  controls: 'M13 8a5 5 0 1 1-10 0 5 5 0 1 1 10 0 M18 3l10 5-10 5z M3 18h10v10H3z M19 18v10M26 18v10',
  play: 'M9 4v24l14-12z',
  pause: 'M11 5v22M21 5v22',
  rewind: 'M16 6L6 16l10 10 M25 6L15 16l10 10',
  forward: 'M7 6l10 10L7 26 M16 6l10 10-10 10',
  previous: 'M6 6v20M24 6L12 16l12 10',
  next: 'M26 6v20M8 6l12 10L8 26',
  louder: 'M4 13h5l8-8v22l-8-8H4z M21 11q5 5 0 10M25 7q8 9 0 18',
  softer: 'M4 13h5l8-8v22l-8-8H4z M21 11q5 5 0 10',
  mute: 'M4 13h5l8-8v22l-8-8H4z M5 28L28 4',
  check: 'M4 16l8 8L28 7',
};
export function icon(key) {
  return '<svg aria-hidden="true" viewBox="0 0 32 32"><path d="' + paths[key] + '"/></svg>';
}
export function artwork(name) {
  const presets = [
    [/sonos|music|listen/i, 'music', '#e5a1eb'],
    [/cube/i, 'cube', '#a79dff'],
    [/fire|movie|media player/i, 'stream', '#ffb078'],
    [/cast/i, 'cast', '#70e1bb'],
    [/switch|matrix|hdmi|electronics/i, 'box', '#94aece'],
    [/dvr|satellite|humax|freesat/i, 'dish', '#ffcf72'],
    [/pc|computer/i, 'pc', '#78d8ee'],
    [/audio|speaker/i, 'sound', '#b5a1ff'],
  ];
  const [, glyph, color] = presets.find(([pattern]) => pattern.test(name)) || [null, 'tv', '#86b9ff'];
  return '<span class="symbol" style="--tint:' + color + '">' + icon(glyph) + '</span>';
}
