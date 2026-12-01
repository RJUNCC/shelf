// An EPUB on the phone, with foliate-js (the same version Shelf uses on the
// computer, so places, which are EPUB CFIs, mean the same on both).
import '../vendor/foliate/view.js'

export const themes = {
    paper: { bg: '#fbfaf6', fg: '#1f1f1f', link: '#1a5fb4', dark: false },
    sepia: { bg: '#f4ecd8', fg: '#4b3a26', link: '#8a4b14', dark: false },
    night: { bg: '#16161a', fg: '#d8d6d0', link: '#8ab4f8', dark: true },
    black: { bg: '#000000', fg: '#c9c9c9', link: '#8ab4f8', dark: true },
}

const css = (theme, size) => {
    const t = themes[theme] ?? themes.night
    return `
    html { color-scheme: ${t.dark ? 'dark' : 'light'}; color: ${t.fg} !important; background: ${t.bg} !important;
           font-size: ${size}% !important; -webkit-text-size-adjust: none; }
    body { color: inherit !important; background: transparent !important; }
    ${t.dark ? 'img { filter: brightness(0.9); }' : ''}
    a:link, a:visited { color: ${t.link} !important; }
    p, li, blockquote, dd { line-height: 1.55; hyphens: auto; widows: 2; orphans: 2; }
    pre { white-space: pre-wrap !important; }
    img, svg { max-width: 100%; }`
}

// `onPlace(cfi, fraction, chapter)` on every page turn; `onTap()` for a tap
// in the middle third (show or hide the bars).
export async function open(host, blob, book, { theme = 'night', size = 100, onPlace, onTap }) {
    const view = document.createElement('foliate-view')
    view.style.cssText = 'display:block;width:100%;height:100%'
    host.append(view)
    host.style.background = (themes[theme] ?? themes.night).bg
    await view.open(new File([blob], book.fileName || 'book.epub', { type: 'application/epub+zip' }))

    const layout = () => {
        const r = view.renderer
        r.setAttribute('flow', 'paginated')
        r.setAttribute('margin', '44px')
        r.setAttribute('gap', '7%')
        r.setAttribute('max-column-count', '1')
        r.setStyles?.(css(theme, size))
    }
    layout()

    view.addEventListener('relocate', ({ detail }) =>
        onPlace?.(detail.cfi ?? '', Number.isFinite(detail.fraction) ? detail.fraction : 0, detail.tocItem?.label?.trim() ?? ''))
    // Taps on the outer quarters turn the page, as on an e-reader; the
    // middle shows the bars. Swipes are the paginator's own.
    view.addEventListener('load', ({ detail: { doc } }) => {
        doc.addEventListener('click', event => {
            if (event.target.closest?.('a[href]')) return
            if (!doc.getSelection()?.isCollapsed) return
            const frame = doc.defaultView.frameElement
            const left = frame ? frame.getBoundingClientRect().left : 0
            const x = (left + event.clientX) / window.innerWidth
            if (x < 0.25) view.goLeft()
            else if (x > 0.75) view.goRight()
            else onTap?.()
        })
    })
    view.addEventListener('external-link', e => e.preventDefault())

    try {
        await view.init({ lastLocation: book.location || null, showTextStart: !book.location })
    } catch {
        await view.init({ lastLocation: null, showTextStart: true })   // a place from another copy of the book
    }

    const flatten = (items, depth = 0) => (items ?? []).flatMap(i =>
        [{ label: i.label?.trim() ?? '', href: i.href, depth }, ...flatten(i.subitems, depth + 1)])

    return {
        toc: flatten(view.book.toc),
        next: () => view.next(),
        prev: () => view.prev(),
        goTo: href => view.goTo(href),
        goToFraction: f => view.goToFraction(f),
        setTheme: name => { theme = name; host.style.background = themes[name].bg; layout() },
        setSize: s => { size = s; layout() },
        close: () => { view.close?.(); view.remove() },
    }
}

// The cover, for the library.
export async function cover(blob) {
    const { makeBook } = await import('../vendor/foliate/view.js')
    try {
        const book = await makeBook(new File([blob], 'book.epub', { type: 'application/epub+zip' }))
        return (await book.getCover?.()) ?? null
    } catch { return null }
}
