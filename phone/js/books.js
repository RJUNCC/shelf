// The library as the sync folder holds it, one book per content id (cid):
//   b/<cid>   {title, author, format, added, edited?}
//   bb/<cid>  {blob, name}         the file, in files/
//   bp/<cid>  {location, progress} an EPUB CFI, or a PDF page index as text
//   bf/<cid>  true                 finished
//   bo/<cid>  ms                   last opened
//   bc/<cid>  [names], sorted      its collections
//   c/<name>  true                 a collection
// Same shapes as src/sync.cpp writes and reads.

export function books(folder) {
    const list = []
    for (const [key, about] of folder.entries('b/')) {
        const cid = key.slice(2)
        const file = folder.get('bb/' + cid) ?? {}
        const place = folder.get('bp/' + cid) ?? {}
        list.push({
            cid,
            title: String(about.title ?? ''),
            author: String(about.author ?? ''),
            format: about.format === 'pdf' ? 'pdf' : 'epub',
            added: Number(about.added) || 0,
            edited: about.edited === true,
            blob: String(file.blob ?? ''),
            fileName: String(file.name ?? ''),
            location: String(place.location ?? ''),
            progress: Number(place.progress) || 0,
            finished: folder.get('bf/' + cid) === true,
            lastOpened: Number(folder.get('bo/' + cid)) || 0,
            collections: Array.isArray(folder.get('bc/' + cid)) ? folder.get('bc/' + cid).map(String) : [],
        })
    }
    return list
}

export function book(folder, cid) { return books(folder).find(b => b.cid === cid) ?? null }

export function collections(folder) {
    return [...folder.entries('c/')].map(([key]) => key.slice(2))
        .sort((a, b) => a.localeCompare(b, undefined, { sensitivity: 'base' }))
}

// "The Hobbit" under H, as on the computer.
export function sortKey(title) {
    const t = title.trim().toLowerCase()
    for (const article of ['the ', 'a ', 'an ']) if (t.startsWith(article)) return t.slice(article.length)
    return t
}

// A name the user gives a book; an empty title can't be undone here (the
// computer reads the book's own title from the file), so it's refused.
export function rename(folder, cid, title, author) {
    const about = folder.get('b/' + cid)
    title = title.trim()
    if (!about || !title) return false
    return folder.set('b/' + cid, { ...about, title, author: author.trim(), edited: true })
}

export function setCollections(folder, cid, names) {
    const list = [...new Set(names.map(n => n.trim()).filter(Boolean))].sort()
    for (const name of list) if (folder.get('c/' + name) === undefined) folder.set('c/' + name, true)
    return list.length ? folder.set('bc/' + cid, list) : folder.remove('bc/' + cid)
}

export function createCollection(folder, name) {
    name = name.trim()
    if (!name || collections(folder).some(c => c.toLowerCase() === name.toLowerCase())) return false
    return folder.set('c/' + name, true)
}

export function saveProgress(folder, cid, location, progress) {
    return folder.set('bp/' + cid, { location: String(location), progress: Math.max(0, Math.min(1, Number(progress) || 0)) })
}

export function markOpened(folder, cid) { return folder.set('bo/' + cid, Date.now()) }

export function setFinished(folder, cid, finished) {
    return finished ? folder.set('bf/' + cid, true) : folder.remove('bf/' + cid)
}
