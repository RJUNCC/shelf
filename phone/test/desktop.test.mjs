// The phone and Shelf on a computer, through one sync folder, with the
// computer's real sync code (tests/shelf_tests: phoneFixtureWrite/Read).
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { existsSync, mkdtempSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import { Folder } from '../js/folder.js'
import * as Books from '../js/books.js'
import { fsDrive } from './fsdrive.mjs'

const here = path.dirname(fileURLToPath(import.meta.url))
const binary = process.env.SHELF_TESTS ?? path.resolve(here, '../../build/tests/shelf_tests')

test('the phone and a computer share one folder', { skip: !existsSync(binary) && 'build tests/shelf_tests first' }, async () => {
    const dir = mkdtempSync(path.join(tmpdir(), 'shelf-phone-'))
    try {
        const run = name => execFileSync(binary, [name], {
            env: { ...process.env, SHELF_PHONE_FIXTURE: dir, QT_QPA_PLATFORM: 'offscreen' }, encoding: 'utf8' })
        run('phoneFixtureWrite')

        const phone = new Folder(fsDrive(path.join(dir, 'cloud', 'Shelf')), 'ffffffffffffffff')
        await phone.pull()
        const [b] = Books.books(phone)
        assert.equal(b.title, 'Biology')
        assert.equal(b.location, 'epubcfi(/6/4!/4/2)')
        assert.equal(b.progress, 0.25)
        assert.deepEqual(b.collections, ['Science'])
        assert.match(b.blob, /^[0-9a-f]{20}\.epub$/)

        Books.rename(phone, b.cid, 'Phone Title', 'Phone Author')
        Books.saveProgress(phone, b.cid, 'epubcfi(/6/12!/4/2)', 0.66)
        Books.setFinished(phone, b.cid, true)
        Books.setCollections(phone, b.cid, [...b.collections, 'Phone'])
        await phone.push()

        const out = run('phoneFixtureRead')
        assert.match(out, /PASS {3}: ShelfTests::phoneFixtureRead\(\)/)
    } finally {
        rmSync(dir, { recursive: true, force: true })
    }
})
