// Where the Shelf folder is read from: the user's OneDrive (Microsoft Graph),
// or, for development, a local folder served by phone/dev/server.mjs.
// Both give the same few calls, with paths inside the Shelf folder:
//   list(dir)              → [{name, folder, size, etag, url}], [] if missing
//   readText(item)         → a listed file's text
//   readBlob(item, onProgress) → a listed file's contents
//   writeText(path, text)

const GRAPH = 'https://graph.microsoft.com/v1.0'

const encodePath = p => p.split('/').filter(Boolean).map(encodeURIComponent).join('/')

async function readWithProgress(response, size, onProgress) {
    if (!response.body || !onProgress) return response.blob()
    const reader = response.body.getReader()
    const parts = []
    let done = 0
    for (;;) {
        const { value, done: finished } = await reader.read()
        if (finished) break
        parts.push(value)
        done += value.length
        onProgress(size ? done / size : -1)
    }
    return new Blob(parts)
}

export class DriveError extends Error {
    constructor(message, status) {
        super(message)
        this.status = status
    }
}

// `token()` gives a Graph access token; `root` is the Shelf folder's path
// in OneDrive ("Shelf" when it was chosen at the top of OneDrive).
export function graphDrive(token, root = 'Shelf') {
    const call = async (url, init = {}) => {
        const response = await fetch(url, {
            ...init,
            headers: { ...(init.headers ?? {}), Authorization: 'Bearer ' + await token() },
        })
        if (response.status === 429 || response.status === 503) {
            const wait = Number(response.headers.get('Retry-After')) || 5
            await new Promise(r => setTimeout(r, Math.min(wait, 30) * 1000))
            return call(url, init)
        }
        return response
    }
    const at = rel => `${GRAPH}/me/drive/root:/${encodePath(root + '/' + rel)}`
    return {
        root,
        async list(dir) {
            const items = []
            let url = `${at(dir)}:/children?$top=999`
            while (url) {
                const response = await call(url)
                if (response.status === 404) return []
                if (!response.ok) throw new DriveError(`OneDrive said ${response.status}`, response.status)
                const page = await response.json()
                for (const item of page.value ?? [])
                    items.push({
                        name: item.name,
                        folder: !!item.folder,
                        size: item.size ?? 0,
                        etag: item.eTag ?? item.cTag ?? '',
                        url: item['@microsoft.graph.downloadUrl'] ?? '',
                        id: item.id,
                    })
                url = page['@odata.nextLink'] ?? ''
            }
            return items
        },
        // Download links in a listing need no sign-in and work across origins.
        async readText(item) {
            const response = await fetch(item.url, { cache: 'no-store' })
            if (!response.ok) throw new DriveError(`Couldn't download ${item.name}`, response.status)
            return response.text()
        },
        async readBlob(item, onProgress) {
            const response = await fetch(item.url)
            if (!response.ok) throw new DriveError(`Couldn't download ${item.name}`, response.status)
            return readWithProgress(response, item.size, onProgress)
        },
        async writeText(rel, text) {
            // A simple upload by path makes any folders it needs.
            const response = await call(`${at(rel)}:/content`, {
                method: 'PUT',
                headers: { 'Content-Type': 'application/json' },
                body: text,
            })
            if (!response.ok) throw new DriveError(`Couldn't save to OneDrive (${response.status})`, response.status)
        },
        // Whether the Shelf folder is there at all.
        async exists() {
            const response = await call(at(''))
            return response.ok
        },
    }
}

// The dev server's stand-in for OneDrive.
export function localDrive(base = '/fake') {
    const q = p => encodeURIComponent(p)
    return {
        root: 'local',
        async list(dir) {
            const response = await fetch(`${base}/list?path=${q(dir)}`, { cache: 'no-store' })
            return response.ok ? response.json() : []
        },
        async readText(item) { return (await fetch(item.url, { cache: 'no-store' })).text() },
        async readBlob(item, onProgress) { return readWithProgress(await fetch(item.url), item.size, onProgress) },
        async writeText(rel, text) {
            const response = await fetch(`${base}/file?path=${q(rel)}`, { method: 'PUT', body: text })
            if (!response.ok) throw new DriveError('Could not save', response.status)
        },
        async exists() { return true },
    }
}
