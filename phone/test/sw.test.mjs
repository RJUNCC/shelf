// The service worker must save every file the app uses, or Shelf breaks
// offline the first time a missing one is needed.
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync, readdirSync, statSync } from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const app = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')
const skip = new Set(['sw.js', 'VERSION', 'LICENSE'])

function walk(dir, out = []) {
    for (const name of readdirSync(dir)) {
        const full = path.join(dir, name)
        const rel = path.relative(app, full)
        if (rel === 'test' || rel === 'dev') continue
        if (statSync(full).isDirectory()) walk(full, out)
        else if (!skip.has(name) && !name.endsWith('.map') && !name.endsWith('.md')) out.push(rel.split(path.sep).join('/'))
    }
    return out
}

test('the service worker lists every app file', () => {
    const listed = [...readFileSync(path.join(app, 'sw.js'), 'utf8').matchAll(/^ {4}'([^']+)',$/gm)].map(m => m[1])
    assert.deepEqual(listed.filter(f => f !== './').sort(), walk(app).sort())
})
