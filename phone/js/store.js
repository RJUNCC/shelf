// What the phone keeps between visits, in IndexedDB:
//   kv      settings, this phone's device id, the sync state
//   files   downloaded books, by their name in files/ ({blob, size, used})
//   covers  cover pictures, by book
// Nothing here is the only copy of anything that matters: places, names
// and collections go to OneDrive, and books come down again.

const DB = 'shelf'
let opened = null

function db() {
    opened ??= new Promise((resolve, reject) => {
        const request = indexedDB.open(DB, 1)
        request.onupgradeneeded = () => {
            for (const name of ['kv', 'files', 'covers'])
                if (!request.result.objectStoreNames.contains(name)) request.result.createObjectStore(name)
        }
        request.onsuccess = () => resolve(request.result)
        request.onerror = () => reject(request.error)
    })
    return opened
}

function run(store, mode, work) {
    return db().then(d => new Promise((resolve, reject) => {
        const tx = d.transaction(store, mode)
        const result = work(tx.objectStore(store))
        tx.oncomplete = () => resolve(result?.result)
        tx.onerror = () => reject(tx.error)
        tx.onabort = () => reject(tx.error)
    }))
}

export const get = (store, key) => run(store, 'readonly', s => s.get(key))
export const put = (store, key, value) => run(store, 'readwrite', s => s.put(value, key))
export const del = (store, key) => run(store, 'readwrite', s => s.delete(key))
export const keys = store => run(store, 'readonly', s => s.getAllKeys())

// Asks the browser not to clear this site's storage when space runs low.
// Safari decides by itself (a home screen app is more likely to get it),
// so it's asked on every start.
export async function persist() {
    try {
        if (await navigator.storage?.persisted?.()) return true
        return (await navigator.storage?.persist?.()) ?? false
    } catch { return false }
}

export async function estimate() {
    try { return await navigator.storage.estimate() } catch { return { usage: 0, quota: 0 } }
}
