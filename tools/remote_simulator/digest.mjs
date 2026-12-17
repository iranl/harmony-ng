import { createHash } from 'node:crypto'
import { join } from 'node:path'
import fs from 'node:fs'

export function hash(root, paths) {
  const h = createHash('sha256')
  function add(p) {
    const full = join(root, p),
      stat = fs.lstatSync(full)
    if (stat.isDirectory()) for (const f of fs.readdirSync(full).sort()) add(p + '/' + f)
    else if (stat.isFile()) h.update(JSON.stringify([p, stat.size])).update(fs.readFileSync(full))
    else throw Error('Non-regular input ' + p)
  }
  paths.forEach(add)
  return h.digest('hex')
}
