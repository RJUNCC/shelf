// Keeps Shelf working with no connection: every file of the app is saved
// when it's installed. Pages and the app's own code come from the network
// when there is one (so updates arrive) and from the saved copy when not;
// the big libraries are served saved and refreshed in the background.
// OneDrive itself is never touched here.
const CACHE = 'shelf-1'
const FILES = [
    './',
    'icons/icon-180.png',
    'icons/icon-192.png',
    'icons/icon-512.png',
    'icons/maskable-512.png',
    'index.html',
    'js/app.js',
    'js/auth.js',
    'js/books.js',
    'js/drive.js',
    'js/folder.js',
    'js/reader-epub.js',
    'js/reader-pdf.js',
    'js/store.js',
    'manifest.webmanifest',
    'style.css',
    'vendor/foliate/comic-book.js',
    'vendor/foliate/dict.js',
    'vendor/foliate/epub.js',
    'vendor/foliate/epubcfi.js',
    'vendor/foliate/fb2.js',
    'vendor/foliate/fixed-layout.js',
    'vendor/foliate/footnotes.js',
    'vendor/foliate/mobi.js',
    'vendor/foliate/overlayer.js',
    'vendor/foliate/paginator.js',
    'vendor/foliate/progress.js',
    'vendor/foliate/quote-image.js',
    'vendor/foliate/search.js',
    'vendor/foliate/text-walker.js',
    'vendor/foliate/tts.js',
    'vendor/foliate/uri-template.js',
    'vendor/foliate/vendor/fflate.js',
    'vendor/foliate/vendor/zip.js',
    'vendor/foliate/view.js',
    'vendor/msal/msal-browser.min.js',
    'vendor/msal/msal-redirect-bridge.min.js',
    'vendor/pdfjs/pdf.min.mjs',
    'vendor/pdfjs/pdf.worker.min.mjs',
    'vendor/pdfjs/standard_fonts/FoxitDingbats.pfb',
    'vendor/pdfjs/standard_fonts/FoxitFixed.pfb',
    'vendor/pdfjs/standard_fonts/FoxitFixedBold.pfb',
    'vendor/pdfjs/standard_fonts/FoxitFixedBoldItalic.pfb',
    'vendor/pdfjs/standard_fonts/FoxitFixedItalic.pfb',
    'vendor/pdfjs/standard_fonts/FoxitSerif.pfb',
    'vendor/pdfjs/standard_fonts/FoxitSerifBold.pfb',
    'vendor/pdfjs/standard_fonts/FoxitSerifBoldItalic.pfb',
    'vendor/pdfjs/standard_fonts/FoxitSerifItalic.pfb',
    'vendor/pdfjs/standard_fonts/FoxitSymbol.pfb',
    'vendor/pdfjs/standard_fonts/LICENSE_FOXIT',
    'vendor/pdfjs/standard_fonts/LICENSE_LIBERATION',
    'vendor/pdfjs/standard_fonts/LiberationSans-Bold.ttf',
    'vendor/pdfjs/standard_fonts/LiberationSans-BoldItalic.ttf',
    'vendor/pdfjs/standard_fonts/LiberationSans-Italic.ttf',
    'vendor/pdfjs/standard_fonts/LiberationSans-Regular.ttf',
]

self.addEventListener('install', event => {
    event.waitUntil(caches.open(CACHE).then(c => c.addAll(FILES)).then(() => self.skipWaiting()))
})

self.addEventListener('activate', event => {
    event.waitUntil(caches.keys()
        .then(keys => Promise.all(keys.filter(k => k !== CACHE).map(k => caches.delete(k))))
        .then(() => self.clients.claim()))
})

self.addEventListener('fetch', event => {
    const url = new URL(event.request.url)
    if (event.request.method !== 'GET' || url.origin !== location.origin) return
    const saved = () => caches.match(event.request, { ignoreSearch: true })
    if (url.pathname.includes('/vendor/')) {
        const fresh = fetch(event.request).then(r => {
            if (r.ok) caches.open(CACHE).then(c => c.put(event.request, r.clone()))
            return r
        })
        event.respondWith(saved().then(r => r ?? fresh))
        event.waitUntil(fresh.catch(() => {}))
        return
    }
    event.respondWith(fetch(event.request).then(r => {
        if (r.ok && !url.search) caches.open(CACHE).then(c => c.put(event.request, r.clone()))
        return r
    }).catch(() => saved().then(r => r ?? caches.match('./'))))
})
