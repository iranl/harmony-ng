import { createHash } from 'node:crypto'
import { crc32, deflateSync } from 'node:zlib'
export const sha = (b) => createHash('sha256').update(b).digest('hex')
function chunk(type, data) {
  const c = Buffer.alloc(12 + data.length)
  c.writeUInt32BE(data.length)
  c.write(type, 4)
  data.copy(c, 8)
  c.writeUInt32BE(crc32(c.subarray(4, -4)), c.length - 4)
  return c
}
export function png(raw, light = 1, width = 240, height = 320) {
  const header = Buffer.alloc(13)
  header.writeUInt32BE(width)
  header.writeUInt32BE(height, 4)
  header[8] = 8
  header[9] = 2
  const rgb = Buffer.alloc((width * 3 + 1) * height)
  for (let i = 0, j = 0; i < raw.length; i += 2) {
    if (i % (width * 2) === 0) j++
    const p = raw.readUInt16LE(i),
      r = p >> 11,
      g = (p >> 5) & 63,
      b = p & 31
    rgb[j++] = ((r << 3) | (r >> 2)) * light
    rgb[j++] = ((g << 2) | (g >> 4)) * light
    rgb[j++] = ((b << 3) | (b >> 2)) * light
  }
  return Buffer.concat([
    Buffer.from('89504e470d0a1a0a', 'hex'),
    chunk('IHDR', header),
    chunk('IDAT', deflateSync(rgb)),
    chunk('IEND', Buffer.alloc(0)),
  ])
}
