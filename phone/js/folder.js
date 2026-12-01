// The Shelf sync folder, read and written the way Shelf on a computer does
// it (src/sync.cpp), so the phone is just one more computer to the others.
//
//   devices/<device>/<group>.json   {format, device, entries}, every entry
//                                   as [value, time, device]
//   devices/<device>/device.json    {name, system, version, lastSync}
//   files/<hash>.<ext>              books, one copy each
//
// Each device writes only its own folder: everything it knows, by group.
// Merging takes the newest entry of each key (ties go to the larger device
// id), and a deletion is an entry whose value is null.

export const FORMAT = 1

const HEX_ID = /^[0-9a-f]{8,64}$/
const SIMPLE = /^[0-9A-Za-z_-]{1,64}$/
const BOOK_KINDS = new Set(['b', 'bb', 'bp', 'bf', 'bo', 'bc'])
const GROUP_FILE = /^[a-z0-9-]{1,80}\.json$/

// A key's kind and parts, and whether Shelf would accept it (sync.cpp parse()).
export function parse(key) {
    const k = { kind: '', a: '', b: '', valid: false }
    const slash = key.indexOf('/')
    if (slash <= 0) return k
    k.kind = key.slice(0, slash)
    const rest = key.slice(slash + 1)
    if (BOOK_KINDS.has(k.kind) || k.kind === 'o') {
        k.a = rest
        k.valid = HEX_ID.test(rest)
    } else if (k.kind === 'c' || k.kind === 'k') {
        k.a = rest
        k.valid = rest.length > 0 && rest.length < 400
    } else if (k.kind === 'n' || k.kind === 'wd') {
        const s = rest.indexOf('/')
        k.a = s >= 0 ? rest.slice(0, s) : rest
        k.b = s > 0 ? rest.slice(s + 1) : ''
        k.valid = s > 0 && k.b.length > 0 && k.b.length < 200
            && (k.kind === 'n' ? HEX_ID.test(k.a) : SIMPLE.test(k.a))
    } else if (k.kind === 'w' || k.kind === 'wp' || k.kind === 'wo') {
        k.a = rest
        k.valid = SIMPLE.test(rest)
    }
    return k
}

// Which file of a device's folder a key lives in (sync.cpp Key::group()).
export function groupOf(key) {
    const k = parse(key)
    if (k.kind.startsWith('b') || k.kind === 'c') return 'library'
    if (k.kind === 'k') return 'cards'
    if (k.kind === 'n') return 'notes-' + k.a
    if (k.kind.startsWith('w')) return 'ws-' + k.a
    return 'outlines'
}

export const newer = (x, y) => x.t !== y.t ? x.t > y.t : x.by > y.by

export const entryFrom = json => Array.isArray(json)
    ? { v: json[0] === undefined ? null : json[0], t: Number(json[1]) || 0, by: String(json[2] ?? '') }
    : null
export const entryJson = e => [e.v, e.t, e.by]

export function newDeviceId() {
    const bytes = new Uint8Array(8)
    crypto.getRandomValues(bytes)
    return [...bytes].map(b => b.toString(16).padStart(2, '0')).join('')
}

// `drive` reads and writes paths inside the Shelf folder:
//   list(dir)        → [{name, folder, size, etag, url}], [] when missing
//   readText(item)   → the text of a listed file
//   writeText(path, text)
export class Folder {
    constructor(drive, me, { name = 'iPhone', system = 'iOS', version = 'web' } = {}) {
        if (!HEX_ID.test(me)) throw new Error('bad device id')
        this.drive = drive
        this.me = me
        this.about = { name, system, version }
        this.merged = new Map()      // key → {v, t, by}
        this.files = new Map()       // path → {etag, entries: [[key, entry]]}
        this.dirty = new Set()       // groups this device has to write
        this.devices = []            // the other devices: [{id, name, system, lastSync}]
        this.newerFormat = false
        this.noted = 0               // when device.json was last written
    }

    get(key) {
        const e = this.merged.get(key)
        return e && e.v !== null ? e.v : undefined
    }

    // Every live entry whose key starts with `prefix`, as [key, value].
    *entries(prefix = '') {
        for (const [key, e] of this.merged)
            if (key.startsWith(prefix) && e.v !== null) yield [key, e.v]
    }

    // A change made here. Stamped after whatever it replaces, so it wins
    // even if this clock is a little behind another computer's.
    set(key, value) {
        if (!parse(key).valid) throw new Error('bad key ' + key)
        const had = this.merged.get(key)
        const v = value === undefined ? null : value
        if (had && JSON.stringify(had.v) === JSON.stringify(v)) return false
        const t = Math.max(Date.now(), had ? had.t + 1 : 0)
        this.merged.set(key, { v, t, by: this.me })
        this.dirty.add(groupOf(key))
        return true
    }
    remove(key) { return this.merged.has(key) ? this.set(key, null) : false }

    take(key, entry) {
        const mine = this.merged.get(key)
        if (!mine || newer(entry, mine)) this.merged.set(key, entry)
    }

    // Reads what every device has written (this one's too, so a phone that
    // lost its storage gets its own changes back). Files whose etag hasn't
    // changed aren't downloaded again.
    async pull() {
        const devices = await this.drive.list('devices')
        const seen = new Set()
        const others = []
        for (const dir of devices) {
            if (!dir.folder || !HEX_ID.test(dir.name)) continue
            const files = await this.drive.list('devices/' + dir.name)
            for (const file of files) {
                if (file.folder) continue
                const path = `devices/${dir.name}/${file.name}`
                if (file.name === 'device.json') {
                    if (dir.name !== this.me) {
                        try {
                            const d = JSON.parse(await this.drive.readText(file))
                            others.push({ id: dir.name, name: String(d.name ?? ''), system: String(d.system ?? ''),
                                lastSync: Number(d.lastSync) || 0 })
                        } catch { /* half-arrived; next time */ }
                    }
                    continue
                }
                if (!GROUP_FILE.test(file.name)) continue
                seen.add(path)
                const cached = this.files.get(path)
                if (!cached || cached.etag !== file.etag) {
                    let root
                    try { root = JSON.parse(await this.drive.readText(file)) } catch { root = null }
                    // Half-arrived or damaged: keep what was read before.
                    if (root && typeof root === 'object') {
                        if (Number(root.format) > FORMAT) { this.newerFormat = true; continue }
                        const entries = []
                        for (const [key, json] of Object.entries(root.entries ?? {})) {
                            const e = entryFrom(json)
                            if (e && parse(key).valid) entries.push([key, e])
                        }
                        this.files.set(path, { etag: file.etag, entries })
                    }
                }
                for (const [key, e] of this.files.get(path)?.entries ?? []) this.take(key, e)
            }
        }
        for (const path of [...this.files.keys()]) if (!seen.has(path)) this.files.delete(path)
        this.devices = others
    }

    // Writes the groups changed here, each whole (as computers do), and says
    // when this device last synced.
    async push() {
        const groups = [...this.dirty]
        for (const group of groups) {
            const entries = {}
            for (const [key, e] of this.merged) if (groupOf(key) === group) entries[key] = entryJson(e)
            await this.drive.writeText(`devices/${this.me}/${group}.json`,
                JSON.stringify({ format: FORMAT, device: this.me, entries }))
            this.dirty.delete(group)
        }
        // Like computers, say when this device last synced every ten minutes
        // at most, so turning pages doesn't keep rewriting it.
        if (groups.length || Date.now() - this.noted > 10 * 60 * 1000) {
            await this.drive.writeText(`devices/${this.me}/device.json`,
                JSON.stringify({ ...this.about, lastSync: Date.now() }))
            this.noted = Date.now()
        }
        return groups.length
    }

    // For keeping between visits (IndexedDB).
    save() {
        return {
            me: this.me,
            merged: [...this.merged].map(([k, e]) => [k, entryJson(e)]),
            files: [...this.files].map(([p, f]) => [p, f.etag, f.entries.map(([k, e]) => [k, entryJson(e)])]),
            dirty: [...this.dirty],
            devices: this.devices,
            noted: this.noted,
        }
    }
    restore(saved) {
        if (!saved || saved.me !== this.me) return
        this.merged = new Map(saved.merged.map(([k, e]) => [k, entryFrom(e)]))
        this.files = new Map(saved.files.map(([p, etag, entries]) =>
            [p, { etag, entries: entries.map(([k, e]) => [k, entryFrom(e)]) }]))
        this.dirty = new Set(saved.dirty)
        this.devices = saved.devices ?? []
        this.noted = Number(saved.noted) || 0
    }
}
