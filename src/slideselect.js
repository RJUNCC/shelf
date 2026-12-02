.pragma library
// Selecting text on a slide that is only a picture, over the words OCR read
// on it ([{t, x, y, w, h, line}] in PDF points and reading order): a drag
// takes the words from the one nearest its start to the one nearest its
// end, a double click one word, a triple click its line.

// The word at a point, or the nearest one; -1 when none is within `reach`.
function nearest(words, p, reach) {
    let best = -1, bestDistance = Infinity
    for (let i = 0; i < words.length; ++i) {
        const w = words[i]
        const dx = Math.max(w.x - p.x, 0, p.x - (w.x + w.w))
        const dy = Math.max(w.y - p.y, 0, p.y - (w.y + w.h))
        // Rows count more than columns, so a point between two lines picks
        // its own line's word rather than one above it.
        const d = Math.hypot(dx, dy * 2)
        if (d < bestDistance) { bestDistance = d; best = i }
    }
    return bestDistance <= reach ? best : -1
}

// {text, boxes: [{x, y, width, height}]} (a box per line), or null.
function select(words, from, to, unit) {
    if (!words || words.length === 0)
        return null
    let a = nearest(words, from, 40)
    if (a < 0)
        return null
    let b = unit === "drag" ? nearest(words, to, 1e9) : a
    if (a > b) { const t = a; a = b; b = t }
    if (unit === "sentence") {
        const line = words[a].line
        while (a > 0 && words[a - 1].line === line) --a
        while (b + 1 < words.length && words[b + 1].line === line) ++b
    }
    const chosen = words.slice(a, b + 1)
    let text = "", boxes = [], box = null, line = -1
    for (const w of chosen) {
        if (w.line !== line) {
            if (box) boxes.push(box)
            text += (text ? "\n" : "") + w.t
            box = { x: w.x, y: w.y, width: w.w, height: w.h }
            line = w.line
        } else {
            text += " " + w.t
            const right = Math.max(box.x + box.width, w.x + w.w), bottom = Math.max(box.y + box.height, w.y + w.h)
            box.x = Math.min(box.x, w.x); box.y = Math.min(box.y, w.y)
            box.width = right - box.x; box.height = bottom - box.y
        }
    }
    if (box) boxes.push(box)
    return { text: text, boxes: boxes }
}
