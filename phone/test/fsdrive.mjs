// A drive on a local folder, shaped like js/drive.js: for tests and the dev server.
import { promises as fs } from 'node:fs'
import path from 'node:path'

export function fsDrive(root) {
    const resolve = rel => {
        const full = path.resolve(root, rel)
        if (full !== path.resolve(root) && !full.startsWith(path.resolve(root) + path.sep)) throw new Error('outside')
        return full
    }
    return {
        async list(dir) {
            let names
            try { names = await fs.readdir(resolve(dir), { withFileTypes: true }) } catch { return [] }
            const out = []
            for (const d of names) {
                const rel = path.posix.join(dir, d.name)
                if (d.isDirectory()) { out.push({ name: d.name, folder: true }); continue }
                const st = await fs.stat(resolve(rel))
                out.push({ name: d.name, folder: false, size: st.size, etag: `${st.mtimeMs}-${st.size}`, path: rel })
            }
            return out
        },
        async readText(item) { return fs.readFile(resolve(item.path), 'utf8') },
        async readBytes(item) { return fs.readFile(resolve(item.path)) },
        async writeText(rel, text) {
            await fs.mkdir(path.dirname(resolve(rel)), { recursive: true })
            await fs.writeFile(resolve(rel), text)
        },
    }
}
