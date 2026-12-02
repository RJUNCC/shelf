.pragma library
// Showing where a cited passage is: the words worth looking for (from the
// question), and the lines of a PDF page that best match them, so the
// reader can lay a soft highlight over them after jumping there.

const stop = new Set(("about above after again also although among because been before being below between both " +
    "could does doing down during each from further have having here into itself just like make more most much " +
    "only other over really same should some such than that their them then there these they this those through " +
    "under until very want what when where which while whom whose will with would your yours explain understand " +
    "please tell show help give means meaning mean know dont doesnt isnt cant").split(" "))

// The question's meaningful words, lower case, at most eight.
function words(text) {
    const out = []
    // Qt's JavaScript has no \p{L}: Latin letters, accented ones, digits.
    for (const w of String(text || "").toLowerCase().match(/[a-z0-9\u00c0-\u024f][a-z0-9\u00c0-\u024f'\u2019-]*/g) || []) {
        const word = w.replace(/['\u2019]s$/, "").replace(/['\u2019]/g, "")
        if (word.length < 4 || stop.has(word) || out.indexOf(word) >= 0)
            continue
        out.push(word)
        if (out.length >= 8)
            break
    }
    return out
}

// How well a piece of text matches: one for each word it has (a word
// matches its plural and other endings too).
function score(text, list) {
    const t = String(text || "").toLowerCase()
    let s = 0
    for (const w of list)
        if (t.indexOf(w.length > 5 ? w.slice(0, w.length - 1) : w) >= 0)
            s += 1
    return s
}

// The run of at most `most` consecutive lines with the best score, as
// [first, last], or null when no line has any of the words.
function bestLines(lines, list, most) {
    const n = lines.length
    const scores = lines.map(l => score(l.text, list))
    let best = null, bestScore = 0
    for (let i = 0; i < n; ++i) {
        if (scores[i] === 0)
            continue
        let total = 0
        for (let j = i; j < Math.min(n, i + (most || 5)); ++j) {
            total += scores[j]
            // A longer run has to earn its lines.
            const value = total - (j - i) * 0.35
            if (value > bestScore) { bestScore = value; best = [i, j] }
        }
    }
    return best
}

// Flat corner lists ([x0, y0, x1, y1, …]) into point lists to draw.
function toPaths(rects) {
    return rects.map(flat => {
        const points = []
        for (let k = 0; k + 1 < flat.length; k += 2)
            points.push(Qt.point(flat[k], flat[k + 1]))
        return points
    })
}
