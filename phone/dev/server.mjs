// Serves the phone app for development, with a local folder standing in for
// OneDrive: node phone/dev/server.mjs <Shelf folder> [port]
// Then open http://localhost:8765/?drive=local
import http from 'node:http'
import { promises as fs } from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import { fsDrive } from '../test/fsdrive.mjs'

const app = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')
const folder = path.resolve(process.argv[2] ?? '.')
const port = Number(process.argv[3] ?? 8765)
const drive = fsDrive(folder)
const types = { '.html': 'text/html', '.js': 'text/javascript', '.mjs': 'text/javascript', '.css': 'text/css',
    '.json': 'application/json', '.webmanifest': 'application/manifest+json', '.png': 'image/png', '.svg': 'image/svg+xml' }

http.createServer(async (req, res) => {
    const url = new URL(req.url, 'http://x')
    try {
        if (url.pathname === '/fake/list') {
            const items = await drive.list(url.searchParams.get('path') ?? '')
            for (const item of items) if (!item.folder) item.url = '/fake/file?path=' + encodeURIComponent(item.path)
            res.writeHead(200, { 'Content-Type': 'application/json' })
            return res.end(JSON.stringify(items))
        }
        if (url.pathname === '/fake/file') {
            const rel = url.searchParams.get('path') ?? ''
            if (req.method === 'PUT') {
                const chunks = []
                for await (const c of req) chunks.push(c)
                await drive.writeText(rel, Buffer.concat(chunks).toString('utf8'))
                res.writeHead(201)
                return res.end()
            }
            const bytes = await drive.readBytes({ path: rel })
            res.writeHead(200, { 'Content-Length': bytes.length })
            return res.end(bytes)
        }
        let file = path.resolve(app, '.' + decodeURIComponent(url.pathname))
        if (!file.startsWith(app)) throw new Error('outside')
        if ((await fs.stat(file)).isDirectory()) file = path.join(file, 'index.html')
        const bytes = await fs.readFile(file)
        res.writeHead(200, { 'Content-Type': types[path.extname(file)] ?? 'application/octet-stream', 'Cache-Control': 'no-store' })
        res.end(bytes)
    } catch (error) {
        res.writeHead(404)
        res.end(String(error.message))
    }
}).listen(port, () => console.log(`http://localhost:${port}/?drive=local  (folder: ${folder})`))
