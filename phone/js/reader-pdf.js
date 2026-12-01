// A PDF on the phone, with pdf.js: the pages one under another, as wide as
// the screen, drawn as they come near. The place is the page index as text
// (counting from 0), as on the computer.
import * as pdfjs from '../vendor/pdfjs/pdf.min.mjs'

pdfjs.GlobalWorkerOptions.workerSrc = new URL('../vendor/pdfjs/pdf.worker.min.mjs', import.meta.url).href
const fonts = new URL('../vendor/pdfjs/standard_fonts/', import.meta.url).href

export async function open(host, blob, book, { onPlace, onTap }) {
    const task = pdfjs.getDocument({ data: new Uint8Array(await blob.arrayBuffer()), standardFontDataUrl: fonts })
    const doc = await task.promise
    const scroller = document.createElement('div')
    scroller.className = 'pdf-pages'
    host.append(scroller)
    host.style.background = '#2a2a30'

    const first = await doc.getPage(1)
    const base = first.getViewport({ scale: 1 })
    const pages = []
    for (let i = 0; i < doc.numPages; ++i) {
        const page = document.createElement('div')
        page.className = 'pdf-page'
        page.style.aspectRatio = `${base.width} / ${base.height}`
        page.dataset.index = i
        scroller.append(page)
        pages.push(page)
    }

    const drawn = new Set()
    const draw = async index => {
        if (drawn.has(index)) return
        drawn.add(index)
        const page = await doc.getPage(index + 1)
        const width = pages[index].clientWidth
        const viewport = page.getViewport({ scale: 1 })
        pages[index].style.aspectRatio = `${viewport.width} / ${viewport.height}`
        const ratio = Math.min(window.devicePixelRatio || 1, 3)
        const scaled = page.getViewport({ scale: (width / viewport.width) * ratio })
        const canvas = document.createElement('canvas')
        canvas.width = Math.floor(scaled.width)
        canvas.height = Math.floor(scaled.height)
        await page.render({ canvas, canvasContext: canvas.getContext('2d'), viewport: scaled }).promise
        pages[index].replaceChildren(canvas)
    }
    // Far-away pages give their memory back.
    const forget = index => {
        if (!drawn.has(index)) return
        drawn.delete(index)
        pages[index].replaceChildren()
    }

    let current = 0
    const visible = new IntersectionObserver(entries => {
        for (const e of entries) {
            const index = Number(e.target.dataset.index)
            if (e.isIntersecting) draw(index)
            else if (Math.abs(index - current) > 4) forget(index)
        }
    }, { root: scroller, rootMargin: '150% 0px' })
    pages.forEach(p => visible.observe(p))

    const report = () => {
        const middle = scroller.scrollTop + scroller.clientHeight / 2
        let index = pages.findIndex(p => p.offsetTop + p.offsetHeight > middle)
        if (index < 0) index = pages.length - 1
        if (index !== current) {
            current = index
            onPlace?.(String(index), doc.numPages > 1 ? index / (doc.numPages - 1) : 1, `Page ${index + 1} of ${doc.numPages}`)
        }
    }
    let timer = 0
    scroller.addEventListener('scroll', () => { clearTimeout(timer); timer = setTimeout(report, 150) }, { passive: true })
    scroller.addEventListener('click', () => onTap?.())

    const goTo = index => {
        index = Math.max(0, Math.min(doc.numPages - 1, index))
        scroller.scrollTop = pages[index].offsetTop
        current = -1
        report()
    }
    goTo(parseInt(book.location || '0', 10) || 0)

    const outline = await doc.getOutline().catch(() => null)
    const toc = []
    const walk = async (items, depth) => {
        for (const item of items ?? []) {
            let index = null
            try {
                const dest = typeof item.dest === 'string' ? await doc.getDestination(item.dest) : item.dest
                if (dest?.[0]) index = await doc.getPageIndex(dest[0])
            } catch { /* not a page */ }
            toc.push({ label: item.title, href: index, depth })
            await walk(item.items, depth + 1)
        }
    }
    await walk(outline, 0)

    return {
        toc: toc.filter(t => t.href !== null),
        next: () => goTo(current + 1),
        prev: () => goTo(current - 1),
        goTo: index => goTo(index),
        goToFraction: f => goTo(Math.round(f * (doc.numPages - 1))),
        setTheme: () => {},
        setSize: () => {},
        close: () => { visible.disconnect(); task.destroy(); scroller.remove() },
    }
}

// The first page, small, for the library.
export async function cover(blob) {
    try {
        const task = pdfjs.getDocument({ data: new Uint8Array(await blob.arrayBuffer()), standardFontDataUrl: fonts })
        const doc = await task.promise
        const page = await doc.getPage(1)
        const v = page.getViewport({ scale: 1 })
        const viewport = page.getViewport({ scale: 360 / v.height })
        const canvas = document.createElement('canvas')
        canvas.width = Math.floor(viewport.width)
        canvas.height = Math.floor(viewport.height)
        const ctx = canvas.getContext('2d')
        ctx.fillStyle = '#fff'
        ctx.fillRect(0, 0, canvas.width, canvas.height)
        await page.render({ canvas, canvasContext: ctx, viewport }).promise
        task.destroy()
        return await new Promise(r => canvas.toBlob(r, 'image/jpeg', 0.85))
    } catch { return null }
}
