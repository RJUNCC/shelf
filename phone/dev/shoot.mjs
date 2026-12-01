// Drives the phone app in headless Chromium at iPhone size and saves
// screenshots, for checking the screens without a phone:
//   node phone/dev/shoot.mjs <url> <out dir> <steps.json>
// steps: [{wait: ms, eval: "js", shot: "name"}], run in order.
import { spawn } from 'node:child_process'
import { mkdirSync, readFileSync, writeFileSync, mkdtempSync } from 'node:fs'
import { tmpdir } from 'node:os'
import path from 'node:path'

const [url, out, stepsFile] = process.argv.slice(2)
const steps = JSON.parse(readFileSync(stepsFile, 'utf8'))
mkdirSync(out, { recursive: true })
const profile = mkdtempSync(path.join(tmpdir(), 'shelf-chrome-'))
const port = 9300 + Math.floor(Math.random() * 500)
const chrome = spawn(process.env.CHROMIUM ?? 'chromium', ['--headless=new', `--remote-debugging-port=${port}`,
    `--user-data-dir=${profile}`, '--no-first-run', '--hide-scrollbars', 'about:blank'], { stdio: 'ignore' })
const sleep = ms => new Promise(r => setTimeout(r, ms))

let ws
for (let i = 0; i < 50 && !ws; ++i) {
    try {
        const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()
        const page = list.find(t => t.type === 'page')
        if (page) ws = new WebSocket(page.webSocketDebuggerUrl)
    } catch { await sleep(200) }
}
await new Promise(r => ws.addEventListener('open', r, { once: true }))
let id = 0
const pending = new Map()
const logs = []
ws.addEventListener('message', e => {
    const m = JSON.parse(e.data)
    if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id) }
    if (m.method === 'Runtime.consoleAPICalled') logs.push(`${m.params.type}: ${m.params.args.map(a => a.value ?? a.description).join(' ')}`)
    if (m.method === 'Runtime.exceptionThrown') logs.push(`exception: ${m.params.exceptionDetails.exception?.description ?? m.params.exceptionDetails.text}`)
})
const send = (method, params = {}) => new Promise(r => {
    const i = ++id
    const timer = setTimeout(() => { pending.delete(i); r({ result: { result: { value: `timed out: ${method}` } } }) }, 20000)
    pending.set(i, m => { clearTimeout(timer); r(m) })
    ws.send(JSON.stringify({ id: i, method, params }))
})

await send('Runtime.enable')
// Keep the tab "visible" and focused, or Chromium stops drawing it after a
// while and screenshots wait for frames that never come.
await send('Page.enable')
await send('Page.bringToFront')
await send('Emulation.setFocusEmulationEnabled', { enabled: true })
await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true })
await send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 })
await send('Emulation.setUserAgentOverride', { userAgent: 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.0 Mobile/15E148 Safari/604.1' })
await send('Page.navigate', { url })
for (const step of steps) {
    await sleep(step.wait ?? 500)
    if (step.eval) {
        const r = await send('Runtime.evaluate', { expression: step.eval, awaitPromise: true, returnByValue: true })
        const v = r.result?.result?.value ?? r.result?.exceptionDetails?.exception?.description
        console.log(`eval → ${typeof v === 'string' ? v : JSON.stringify(v)}`)
    }
    if (step.shot) {
        const r = await send('Page.captureScreenshot', { format: 'png', fromSurface: true, optimizeForSpeed: true })
        if (!r.result?.data) { console.log(`shot ${step.shot} failed: ${JSON.stringify(r.error ?? r.result)}`); continue }
        writeFileSync(path.join(out, step.shot + '.png'), Buffer.from(r.result.data, 'base64'))
        console.log(`shot ${step.shot}`)
    }
}
for (const l of logs) console.log('page', l)
chrome.kill()
process.exit(0)
