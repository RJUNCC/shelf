// Shelf on the phone: the library from the OneDrive Shelf folder, a reader,
// and changes (places, names, collections) written back for the computers.
import * as Auth from './auth.js'
import * as Store from './store.js'
import * as Books from './books.js'
import { Folder, newDeviceId } from './folder.js'
import { graphDrive, localDrive } from './drive.js'

const params = new URLSearchParams(location.search)
const LOCAL = params.get('drive') === 'local'
const VERSION = 'web-2'
const KEEP_RECENT = 5                 // books kept downloaded without asking
const COLORS = ['#3b4a6b', '#5b3b6b', '#6b3b4a', '#3b6b5b', '#6b5b3b', '#3b5b6b', '#4a6b3b', '#6b4a3b']

const $ = (sel, root = document) => root.querySelector(sel)
const ICONS = {
    sync: '<path d="M20 11a8 8 0 0 0-14.3-4.9M4 4v4h4M4 13a8 8 0 0 0 14.3 4.9M20 20v-4h-4"/>',
    gear: '<circle cx="12" cy="12" r="3"/><path d="M12 2v3M12 19v3M2 12h3M19 12h3M4.9 4.9l2.1 2.1M17 17l2.1 2.1M4.9 19.1 7 17M17 7l2.1-2.1"/>',
    cloud: '<path d="M7 18h10a4 4 0 0 0 .5-8 6 6 0 0 0-11.5 1.5A3.3 3.3 0 0 0 7 18z"/>',
    back: '<path d="M15 5l-7 7 7 7"/>',
    list: '<path d="M4 6h16M4 12h16M4 18h10"/>',
}
const icon = name => {
    const span = document.createElement('span')
    span.innerHTML = `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">${ICONS[name]}</svg>`
    return span.firstChild
}
function h(tag, attrs = {}, ...children) {
    const node = document.createElement(tag)
    for (const [k, v] of Object.entries(attrs ?? {})) {
        if (v === undefined || v === null || v === false) continue
        if (k.startsWith('on')) node.addEventListener(k.slice(2), v)
        else if (k === 'class') node.className = v
        else if (k === 'style') node.style.cssText = v
        else if (k in node && typeof v !== 'string') node[k] = v
        else node.setAttribute(k, v === true ? '' : v)
    }
    for (const c of children.flat()) if (c !== null && c !== undefined && c !== false) node.append(c instanceof Node ? c : String(c))
    return node
}
const hash = text => { let x = 0; for (let i = 0; i < text.length; ++i) x = (x * 31 + text.charCodeAt(i)) | 0; return Math.abs(x) }
const ago = ms => {
    if (!ms) return 'never'
    const m = Math.floor((Date.now() - ms) / 60000)
    if (m < 1) return 'just now'
    if (m < 60) return `${m} min ago`
    if (m < 1440) return `${Math.floor(m / 60)} h ago`
    return new Date(ms).toLocaleDateString()
}
const mb = bytes => bytes < 1e6 ? `${Math.max(1, Math.round(bytes / 1e3))} KB` : `${(bytes / 1e6).toFixed(bytes < 1e8 ? 1 : 0)} MB`

const state = {
    folder: null,
    filter: 'all',
    search: '',
    syncing: false,
    lastSync: 0,
    error: '',
    covers: new Map(),    // cid → object URL
    downloaded: new Set(),// blob names on the phone
    reader: null,
    settings: { theme: 'night', size: 100, root: 'Shelf' },
}

// ---------- start ----------

async function boot() {
    if ('serviceWorker' in navigator && !LOCAL) navigator.serviceWorker.register('sw.js').catch(() => {})
    let account = null
    if (!LOCAL) {
        try { account = await Auth.start() } catch (error) { return showSignIn(String(error.message ?? error)) }
        if (account === 'bridged') return
        if (!account) return showSignIn()
    }
    state.settings = { ...state.settings, ...((await Store.get('kv', 'settings')) ?? {}) }
    let me = await Store.get('kv', 'device')
    if (!me) { me = newDeviceId(); await Store.put('kv', 'device', me) }
    const drive = LOCAL ? localDrive() : graphDrive(Auth.token, state.settings.root)
    state.folder = new Folder(drive, me, { name: 'iPhone', system: 'iOS', version: VERSION })
    state.folder.restore(await Store.get('kv', 'folder'))
    state.lastSync = (await Store.get('kv', 'lastSync')) ?? 0
    state.downloaded = new Set(await Store.keys('files'))
    for (const cid of await Store.keys('covers')) {
        const blob = await Store.get('covers', cid)
        if (blob) state.covers.set(cid, URL.createObjectURL(blob))
    }
    Store.persist()
    renderLibrary()
    sync()
    setInterval(() => { if (document.visibilityState === 'visible') sync() }, 60000)
    document.addEventListener('visibilitychange', () => document.visibilityState === 'visible' ? sync() : pushNow())
    addEventListener('online', () => sync())
    addEventListener('offline', () => renderStatus())
    // Opens where the user left off.
    const last = await Store.get('kv', 'openBook')
    if (last && Books.book(state.folder, last)) openBook(last, { quiet: true })
}

function showSignIn(error = '') {
    document.body.replaceChildren(h('main', { class: 'signin' },
        h('img', { src: 'icons/icon-192.png', alt: '', class: 'logo' }),
        h('h1', {}, 'Shelf'),
        h('p', {}, 'Your books, reading places and collections from Shelf on your computer, through your OneDrive.'),
        error ? h('p', { class: 'error' }, error) : null,
        h('button', { class: 'accent big', onclick: () => Auth.signIn() }, 'Sign in with Microsoft'),
        h('p', { class: 'small' }, 'On your computer, turn on Settings › Sync in Shelf and choose your OneDrive folder first.'),
        h('p', { class: 'small' }, 'In Safari, tap Share › Add to Home Screen to keep Shelf like an app.')))
}

// ---------- sync ----------

let saveTimer = 0, pushTimer = 0
function saveSoon() {
    clearTimeout(saveTimer)
    saveTimer = setTimeout(() => Store.put('kv', 'folder', state.folder.save()), 300)
}
// A change made here: kept now, sent to OneDrive shortly.
function changed() {
    saveSoon()
    clearTimeout(pushTimer)
    pushTimer = setTimeout(pushNow, 4000)
}
async function pushNow() {
    clearTimeout(pushTimer)
    if (!state.folder?.dirty.size || !navigator.onLine || state.syncing) return
    try {
        await state.folder.push()
        saveSoon()
    } catch (error) { state.error = String(error.message ?? error) }
    renderStatus()
}

async function sync() {
    if (!state.folder || state.syncing || !navigator.onLine) return renderStatus()
    state.syncing = true
    renderStatus()
    try {
        await state.folder.pull()
        await state.folder.push()
        state.lastSync = Date.now()
        state.error = state.folder.newerFormat ? 'A computer has a newer Shelf; reload this page to update.' : ''
        await Store.put('kv', 'folder', state.folder.save())
        await Store.put('kv', 'lastSync', state.lastSync)
        if (!state.reader) renderLibrary()
    } catch (error) {
        state.error = String(error.message ?? error)
    } finally {
        state.syncing = false
        renderStatus()
    }
}

function statusText() {
    if (!navigator.onLine) return 'Offline · changes wait'
    if (state.syncing) return 'Syncing…'
    if (state.error) return state.error
    if (state.lastSync && !state.folder.devices.length && !Books.books(state.folder).length)
        return `No Shelf folder found in OneDrive/${state.settings.root}`
    return `Synced ${ago(state.lastSync)}`
}
function renderStatus() {
    const s = $('#status')
    if (!s) return
    s.textContent = statusText()
    s.className = 'status' + (state.error ? ' bad' : state.syncing ? ' busy' : '')
}

// ---------- library ----------

function visibleBooks() {
    let list = Books.books(state.folder)
    const f = state.filter
    if (f === 'reading') list = list.filter(b => !b.finished && b.progress > 0)
    else if (f === 'finished') list = list.filter(b => b.finished)
    else if (f.startsWith('c:')) list = list.filter(b => b.collections.includes(f.slice(2)))
    const q = state.search.trim().toLowerCase()
    if (q) list = list.filter(b => b.title.toLowerCase().includes(q) || b.author.toLowerCase().includes(q))
    return list.sort((a, b) => Books.sortKey(a.title).localeCompare(Books.sortKey(b.title)))
}

function cover(b, small = false) {
    const url = state.covers.get(b.cid)
    if (url) return h('div', { class: 'cover' + (small ? ' small' : '') }, h('img', { src: url, alt: '' }))
    return h('div', { class: 'cover tile' + (small ? ' small' : ''), style: `background:${COLORS[hash(b.title) % COLORS.length]}` },
        h('div', { class: 't' }, b.title), h('div', { class: 'a' }, b.author))
}

function card(b) {
    let pressTimer = 0, long = false
    return h('div', {
        class: 'card',
        onclick: () => { if (!long) openBook(b.cid) },
        oncontextmenu: e => { e.preventDefault(); bookSheet(b.cid) },
        ontouchstart: () => { long = false; pressTimer = setTimeout(() => { long = true; bookSheet(b.cid) }, 550) },
        ontouchend: () => clearTimeout(pressTimer),
        ontouchmove: () => clearTimeout(pressTimer),
    },
    cover(b),
    h('div', { class: 'badges' },
        !state.downloaded.has(b.blob) ? h('div', { class: 'cloud', title: 'Not on this phone yet' }, icon('cloud')) : null,
        h('button', { class: 'more', 'aria-label': 'More', onclick: e => { e.stopPropagation(); bookSheet(b.cid) } }, '⋯')),
    b.progress > 0 ? h('div', { class: 'bar' }, h('i', { style: `width:${Math.round(b.progress * 100)}%` })) : null,
    h('div', { class: 'title' }, b.title),
    h('div', { class: 'author' }, b.author))
}

function renderLibrary() {
    state.reader = null
    const all = Books.books(state.folder)
    const collections = Books.collections(state.folder)
    const chips = [['all', 'All'], ['reading', 'Reading'], ['finished', 'Finished'], ...collections.map(c => ['c:' + c, c])]
    if (!chips.some(([k]) => k === state.filter)) state.filter = 'all'
    const recent = all.filter(b => b.lastOpened > 0 && !b.finished).sort((a, b) => b.lastOpened - a.lastOpened).slice(0, 6)
    const list = visibleBooks()

    document.body.replaceChildren(h('main', { class: 'library' },
        h('header', {},
            h('div', { class: 'row' },
                h('h1', {}, 'Shelf'),
                h('button', { class: 'icon', 'aria-label': 'Sync now', onclick: () => sync() }, icon('sync')),
                h('button', { class: 'icon', 'aria-label': 'Settings', onclick: settingsSheet }, icon('gear'))),
            h('div', { id: 'status', class: 'status' }),
            h('input', { type: 'search', placeholder: 'Search title or author', value: state.search,
                oninput: e => { state.search = e.target.value; renderGrid() } }),
            h('nav', { class: 'chips' }, chips.map(([key, label]) =>
                h('button', { class: 'chip' + (state.filter === key ? ' on' : ''), onclick: () => { state.filter = key; renderLibrary() } }, label)))),
        state.filter === 'all' && !state.search && recent.length
            ? h('section', {}, h('h2', {}, 'Continue reading'),
                h('div', { class: 'strip' }, recent.map(b => h('div', { class: 'cont', onclick: () => openBook(b.cid) },
                    cover(b, true),
                    h('div', { class: 'meta' }, h('div', { class: 'title' }, b.title),
                        h('div', { class: 'author' }, `${Math.round(b.progress * 100)}%`))))))
            : null,
        h('section', {}, h('h2', {}, state.filter === 'all' ? `All books · ${all.length}` : chips.find(([k]) => k === state.filter)?.[1]),
            h('div', { id: 'grid', class: 'grid' })),
        list.length || all.length ? null : h('p', { class: 'empty' },
            state.lastSync ? 'No books yet. On your computer, books in Shelf with sync on show up here.' : 'Looking in your OneDrive…')))
    renderGrid()
    renderStatus()
}
function renderGrid() {
    const grid = $('#grid')
    if (grid) grid.replaceChildren(...visibleBooks().map(card))
}

// ---------- sheets ----------

function sheet(title, ...content) {
    const close = () => back.remove()
    const back = h('div', { class: 'sheet-back', onclick: e => { if (e.target === back) close() } },
        h('div', { class: 'sheet' }, h('div', { class: 'grab' }), title ? h('h3', {}, title) : null, ...content))
    document.body.append(back)
    return close
}

function bookSheet(cid) {
    const b = Books.book(state.folder, cid)
    if (!b) return
    const here = state.downloaded.has(b.blob)
    const kept = (state.settings.kept ?? []).includes(cid)
    const close = sheet(b.title,
        h('button', { class: 'item', onclick: () => { close(); openBook(cid) } }, 'Open'),
        h('button', { class: 'item', onclick: () => { close(); editSheet(cid) } }, 'Edit details…'),
        h('button', { class: 'item', onclick: () => { close(); collectionsSheet(cid) } },
            'Collections…', b.collections.length ? h('span', { class: 'hint' }, b.collections.join(', ')) : null),
        h('button', { class: 'item', onclick: () => { Books.setFinished(state.folder, cid, !b.finished); changed(); close(); renderLibrary() } },
            b.finished ? 'Mark as unread' : 'Mark as finished'),
        h('button', { class: 'item', onclick: async () => {
            const list = new Set(state.settings.kept ?? [])
            kept ? list.delete(cid) : list.add(cid)
            await saveSettings({ kept: [...list] })
            close()
            if (!kept && !here) download(b).then(renderLibrary).catch(e => toast(e.message))
        } }, kept ? 'Don’t keep on this phone' : 'Keep on this phone'),
        here ? h('button', { class: 'item', onclick: async () => {
            await Store.del('files', b.blob)
            state.downloaded.delete(b.blob)
            close(); renderLibrary()
        } }, 'Remove download') : null)
}

function editSheet(cid) {
    const b = Books.book(state.folder, cid)
    const title = h('input', { value: b.title, placeholder: 'Title' })
    const author = h('input', { value: b.author, placeholder: 'Author' })
    const close = sheet('Edit details',
        h('label', {}, 'Title', title),
        h('label', {}, 'Author', author),
        h('p', { class: 'small' }, 'Only Shelf shows the new name; the file stays as it is. It changes on your computers too.'),
        h('button', { class: 'accent big', onclick: () => {
            if (!title.value.trim()) return title.focus()
            if (Books.rename(state.folder, cid, title.value, author.value)) changed()
            close(); renderLibrary()
        } }, 'Save'))
    setTimeout(() => title.focus(), 50)
}

function collectionsSheet(cid) {
    const b = Books.book(state.folder, cid)
    const chosen = new Set(b.collections)
    const list = h('div', { class: 'checks' })
    const draw = () => list.replaceChildren(...[...new Set([...Books.collections(state.folder), ...chosen])].sort().map(name =>
        h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: chosen.has(name),
            onchange: e => e.target.checked ? chosen.add(name) : chosen.delete(name) }), name)))
    draw()
    const fresh = h('input', { placeholder: 'New collection' })
    const close = sheet('Collections', list,
        h('div', { class: 'row' }, fresh, h('button', { onclick: () => {
            const name = fresh.value.trim()
            if (name) { chosen.add(name); fresh.value = ''; draw() }
        } }, 'Add')),
        h('button', { class: 'accent big', onclick: () => {
            if (Books.setCollections(state.folder, cid, [...chosen])) changed()
            close(); renderLibrary()
        } }, 'Done'))
}

async function settingsSheet() {
    const usage = await Store.estimate()
    const persisted = await navigator.storage?.persisted?.().catch(() => false)
    const devices = state.folder.devices
    const root = h('input', { value: state.settings.root })
    const close = sheet('Settings',
        h('p', { class: 'small' }, statusText()),
        h('h4', {}, 'Your computers'),
        devices.length ? devices.map(d => h('div', { class: 'device' }, `${d.name}${d.system ? ' · ' + d.system : ''}`,
            h('span', { class: 'hint' }, `synced ${ago(d.lastSync)}`)))
            : h('p', { class: 'small' }, 'None yet. Turn on Settings › Sync in Shelf on your computer and choose your OneDrive.'),
        h('h4', {}, 'On this phone'),
        h('p', { class: 'small' }, `${state.downloaded.size} book(s) downloaded · ${mb(usage.usage ?? 0)} used`
            + (persisted ? ' · kept safe from clean-ups' : ' · add Shelf to your Home Screen so iOS keeps it')),
        h('h4', {}, 'Shelf folder in OneDrive'),
        h('div', { class: 'row' }, root, h('button', { onclick: async () => {
            await saveSettings({ root: root.value.trim().replace(/^\/+|\/+$/g, '') || 'Shelf' })
            location.reload()
        } }, 'Use')),
        LOCAL ? null : h('button', { class: 'item danger', onclick: () => { close(); Auth.signOut() } }, 'Sign out'),
        h('p', { class: 'small' }, `Shelf for iPhone ${VERSION}`))
}

async function saveSettings(change) {
    state.settings = { ...state.settings, ...change }
    await Store.put('kv', 'settings', state.settings)
}

let toastTimer = 0
function toast(text) {
    $('.toast')?.remove()
    const t = h('div', { class: 'toast' }, text)
    document.body.append(t)
    clearTimeout(toastTimer)
    toastTimer = setTimeout(() => t.remove(), 3500)
}

// ---------- books on the phone ----------

// The book's bytes, from the phone if it has them, else from OneDrive.
// A saved copy is read into memory straight away: Safari keeps saved files
// on disk, and a Blob read from IndexedDB stops working once that record is
// rewritten or deleted (which made a book open once and then never again).
async function download(b, onProgress) {
    if (!b.blob) throw new Error('This book isn’t in the Shelf folder yet.')
    const have = await Store.get('files', b.blob)
    if (have) {
        try {
            return new Blob([await have.blob.arrayBuffer()], { type: have.blob.type })
        } catch (error) {
            // The phone's copy can't be read; fetch it again.
            await Store.del('files', b.blob)
            state.downloaded.delete(b.blob)
            if (!navigator.onLine) throw new Error('The copy on this phone couldn’t be read. Connect to the internet to download it again.')
        }
    }
    if (!navigator.onLine) throw new Error('This book isn’t on your phone yet, and you’re offline.')
    const items = await state.folder.drive.list('files')
    const item = items.find(i => i.name === b.blob)
    if (!item) throw new Error('The book’s file hasn’t reached OneDrive yet. Try again in a minute.')
    const blob = await state.folder.drive.readBlob(item, onProgress)
    await Store.put('files', b.blob, { blob, size: blob.size, used: Date.now() })
    await touch(b.blob)
    state.downloaded.add(b.blob)
    makeCover(b, blob)
    return blob
}

async function makeCover(b, blob) {
    if (state.covers.has(b.cid)) return
    const mod = b.format === 'pdf' ? await import('./reader-pdf.js') : await import('./reader-epub.js')
    const picture = await mod.cover(blob)
    if (!picture) return
    await Store.put('covers', b.cid, picture)
    state.covers.set(b.cid, URL.createObjectURL(picture))
}

// When each downloaded book was last opened, kept apart from the books so
// opening one never rewrites its saved file (see download()).
async function touch(name) {
    const used = (await Store.get('kv', 'used')) ?? {}
    used[name] = Date.now()
    await Store.put('kv', 'used', used)
}

// Books not opened for a while go, unless kept; the last few stay.
async function tidyDownloads() {
    const used = (await Store.get('kv', 'used')) ?? {}
    const kept = new Set((state.settings.kept ?? []).map(cid => Books.book(state.folder, cid)?.blob).filter(Boolean))
    const recent = new Set(Books.books(state.folder).sort((a, b) => b.lastOpened - a.lastOpened)
        .slice(0, KEEP_RECENT).map(b => b.blob))
    const live = new Set(Books.books(state.folder).map(b => b.blob))
    for (const name of await Store.keys('files')) {
        if (kept.has(name) || recent.has(name)) continue
        const last = used[name] ?? (await Store.get('files', name))?.used ?? 0
        if (!live.has(name) || Date.now() - last > 30 * 86400e3) {
            await Store.del('files', name)
            state.downloaded.delete(name)
            delete used[name]
        }
    }
    await Store.put('kv', 'used', used)
}

// ---------- reading ----------

async function openBook(cid, { quiet = false } = {}) {
    const b = Books.book(state.folder, cid)
    if (!b) return
    const overlay = h('div', { class: 'loading' }, h('div', {}, `Opening ${b.title}…`), h('div', { class: 'bar' }, h('i', { style: 'width:0' })))
    document.body.append(overlay)
    let blob
    try {
        blob = await download(b, p => { if (p >= 0) $('i', overlay).style.width = `${Math.round(p * 100)}%` })
    } catch (error) {
        overlay.remove()
        if (!quiet) toast(error.message)
        return
    }
    await touch(b.blob)
    Books.markOpened(state.folder, cid)
    changed()
    await Store.put('kv', 'openBook', cid)

    const host = h('div', { class: 'page' })
    const top = h('header', { class: 'bar-top' },
        h('button', { class: 'icon', 'aria-label': 'Library', onclick: closeBook }, icon('back')),
        h('div', { class: 'title' }, b.title),
        h('button', { class: 'icon', 'aria-label': 'Contents', onclick: () => contentsSheet() }, icon('list')),
        b.format === 'epub' ? h('button', { class: 'icon', 'aria-label': 'Text', onclick: () => textSheet() }, 'Aa') : null)
    const where = h('div', { class: 'where' })
    const slider = h('input', { type: 'range', min: 0, max: 1000, value: Math.round(b.progress * 1000),
        onchange: e => state.reader?.view.goToFraction(Number(e.target.value) / 1000) })
    const bottom = h('footer', { class: 'bar-bottom' }, slider, where)
    const screen = h('main', { class: 'reader' }, host, top, bottom)
    document.body.replaceChildren(screen)
    const toggle = () => screen.classList.toggle('chrome')

    let placeTimer = 0
    const onPlace = (location, fraction, chapter) => {
        where.textContent = `${chapter ? chapter + ' · ' : ''}${Math.round(fraction * 100)}%`
        slider.value = Math.round(fraction * 1000)
        clearTimeout(placeTimer)
        placeTimer = setTimeout(() => {
            if (location && Books.saveProgress(state.folder, cid, location, fraction)) changed()
        }, 800)
    }
    try {
        const mod = b.format === 'pdf' ? await import('./reader-pdf.js') : await import('./reader-epub.js')
        const view = await mod.open(host, blob, b, { theme: state.settings.theme, size: state.settings.size, onPlace, onTap: toggle })
        state.reader = { cid, view }
    } catch (error) {
        toast(`Couldn’t open this book: ${error.message ?? error}`)
        return closeBook()
    }
    tidyDownloads()
}

async function closeBook() {
    state.reader?.view.close()
    state.reader = null
    await Store.del('kv', 'openBook')
    pushNow()
    renderLibrary()
}

function contentsSheet() {
    const view = state.reader?.view
    if (!view) return
    const close = sheet('Contents', view.toc.length
        ? h('div', { class: 'toc' }, view.toc.map(t => h('button', { class: 'item', style: `padding-left:${16 + t.depth * 16}px`,
            onclick: () => { view.goTo(t.href); close() } }, t.label || '—')))
        : h('p', { class: 'small' }, 'This book has no table of contents.'))
}

function textSheet() {
    const view = state.reader?.view
    const close = sheet('Text',
        h('div', { class: 'row themes' }, ['paper', 'sepia', 'night', 'black'].map(t =>
            h('button', { class: 'swatch ' + t + (state.settings.theme === t ? ' on' : ''), 'aria-label': t, onclick: async () => {
                await saveSettings({ theme: t }); view.setTheme(t); close()
            } }))),
        h('div', { class: 'row' },
            h('button', { onclick: async () => { const s = Math.max(70, state.settings.size - 10); await saveSettings({ size: s }); view.setSize(s) } }, 'A−'),
            h('button', { onclick: async () => { const s = Math.min(200, state.settings.size + 10); await saveSettings({ size: s }); view.setSize(s) } }, 'A+')))
}

boot()
