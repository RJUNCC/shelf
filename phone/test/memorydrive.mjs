// A drive in memory, shaped like js/drive.js, for tests.
export function memoryDrive(initial = {}) {
    const files = new Map(Object.entries(initial))
    const etags = new Map()
    let version = 0
    const touch = path => etags.set(path, String(++version))
    for (const path of files.keys()) touch(path)
    const drive = {
        files,
        reads: 0,
        async list(dir) {
            const prefix = dir.replace(/\/$/, '') + '/'
            const out = new Map()
            for (const path of files.keys()) {
                if (!path.startsWith(prefix)) continue
                const rest = path.slice(prefix.length)
                const slash = rest.indexOf('/')
                if (slash >= 0) out.set(rest.slice(0, slash), { name: rest.slice(0, slash), folder: true })
                else out.set(rest, { name: rest, folder: false, size: files.get(path).length, etag: etags.get(path), path })
            }
            return [...out.values()]
        },
        async readText(item) {
            drive.reads++
            return files.get(item.path)
        },
        async writeText(path, text) {
            files.set(path, text)
            touch(path)
        },
    }
    return drive
}
