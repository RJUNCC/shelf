// Runs inside a web page (an isolated world), after Readability.js, for
// "Save a web article": the article as clean XHTML for an EPUB, what's known
// about it, and its pictures (which Shelf then downloads). Returns JSON.
(() => {
    const meta = (...names) => {
        for (const n of names) {
            const el = document.querySelector(`meta[property="${n}"], meta[name="${n}"], meta[itemprop="${n}"]`)
            if (el?.content?.trim()) return el.content.trim()
        }
        return ''
    }
    // JSON-LD often has the date, the authors and the site's name.
    let ld = {}
    for (const s of document.querySelectorAll('script[type="application/ld+json"]')) {
        try {
            const j = JSON.parse(s.textContent)
            const list = Array.isArray(j) ? j : (j['@graph'] ?? [j])
            const found = list.find(x => /Article|BlogPosting|Report|WebPage/i.test([].concat(x?.['@type'] ?? '').join(' ')))
            if (found) { ld = found; break }
        } catch { /* not JSON */ }
    }
    const names = v => [].concat(v ?? []).map(a => typeof a === 'string' ? a : a?.name).filter(Boolean)

    const article = new Readability(document.cloneNode(true), { charThreshold: 300 }).parse()
    if (!article || !article.content || (article.textContent ?? '').trim().length < 400)
        return JSON.stringify({ error: 'noarticle' })

    const doc = new DOMParser().parseFromString(`<div id="shelf-root">${article.content}</div>`, 'text/html')
    const root = doc.getElementById('shelf-root')

    // <picture>: keep its <img>.
    for (const p of root.querySelectorAll('picture')) {
        const img = p.querySelector('img')
        if (img) p.replaceWith(img); else p.remove()
    }
    // Pictures: the largest of a srcset, else src or a lazy-loading copy.
    const pictures = []
    const absolute = href => { try { return new URL(href, location.href).href } catch { return '' } }
    for (const img of root.querySelectorAll('img')) {
        let src = ''
        const set = img.getAttribute('srcset') || img.getAttribute('data-srcset') || ''
        if (set) {
            const best = set.split(',').map(s => s.trim().split(/\s+/))
                .map(([u, w]) => ({ u, w: parseFloat(w) || 1 })).sort((a, b) => b.w - a.w)[0]
            if (best?.u) src = best.u
        }
        src = src || img.getAttribute('src') || img.getAttribute('data-src') || img.getAttribute('data-original') || ''
        src = absolute(src)
        if (!/^https?:/.test(src) || pictures.length >= 40) { img.remove(); continue }
        const name = 'pic-' + (pictures.length + 1)
        pictures.push({ name, url: src })
        img.setAttribute('src', 'images/' + name)
    }
    root.querySelectorAll('script,style,iframe,object,embed,form,input,button,select,textarea,noscript,link,meta,video,audio,canvas,source,svg')
        .forEach(n => n.remove())
    // Only harmless attributes stay; links become absolute.
    const keep = new Set(['href', 'src', 'alt', 'title', 'colspan', 'rowspan', 'lang', 'dir', 'datetime', 'cite', 'start', 'reversed'])
    for (const el of root.querySelectorAll('*'))
        for (const a of [...el.attributes]) if (!keep.has(a.name.toLowerCase())) el.removeAttribute(a.name)
    for (const a of root.querySelectorAll('a[href]')) {
        const href = absolute(a.getAttribute('href'))
        if (/^(https?|mailto):/.test(href)) a.setAttribute('href', href)
        else a.removeAttribute('href')
    }
    // Empty wrappers left behind.
    for (const el of [...root.querySelectorAll('div,span,p,section')].reverse())
        if (!el.textContent.trim() && !el.querySelector('img')) el.remove()

    const xml = new XMLSerializer()
    const html = [...root.childNodes].map(n => xml.serializeToString(n)).join('\n')
        .replace(/ xmlns="http:\/\/www\.w3\.org\/1999\/xhtml"/g, '')

    // Wikipedia: no one author, and the article as it is now.
    const wiki = /(^|\.)wikipedia\.org$/.test(location.hostname)
    let byline = (article.byline || meta('author', 'article:author', 'parsely-author', 'sailthru.author') || names(ld.author).join(', ') || '').trim()
    byline = byline.replace(/^(by|written by)\s+/i, '').replace(/\s+/g, ' ')
    if (/^https?:\/\//.test(byline) || /^contributors to /i.test(byline) || wiki) byline = ''
    const site = wiki ? 'Wikipedia'
        : (meta('og:site_name') || article.siteName || names(ld.publisher)[0] || meta('application-name')
           || location.hostname.replace(/^www\./, '')).trim()
    // "How Cells Divide | Example Science" → "How Cells Divide".
    let title = (article.title || meta('og:title') || document.title || '').trim()
    for (const sep of [' | ', ' - ', ' — ', ' – ', ' :: ', ' · '])
        if (site && title.toLowerCase().endsWith((sep + site).toLowerCase()) && title.length > (sep + site).length + 3)
            title = title.slice(0, -(sep + site).length).trim()
    return JSON.stringify({
        url: location.href,
        title,
        byline,
        siteName: site,
        published: (wiki ? (ld.dateModified || '')
                    : (article.publishedTime || meta('article:published_time', 'datePublished', 'date', 'DC.date.issued', 'pubdate')
                       || ld.datePublished || '')).trim(),
        lang: (article.lang || document.documentElement.lang || '').trim(),
        excerpt: (article.excerpt || meta('description', 'og:description') || '').trim().slice(0, 600),
        html,
        pictures,
    })
})()
