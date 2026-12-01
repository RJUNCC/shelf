// node --test phone/test
import { test } from 'node:test'
import assert from 'node:assert/strict'
import { Folder, parse, groupOf, newer } from '../js/folder.js'
import * as Books from '../js/books.js'
import { memoryDrive } from './memorydrive.mjs'

const CID = 'a1b2c3d4e5f60718'

test('keys and groups match Shelf on a computer', () => {
    assert.equal(parse('b/' + CID).valid, true)
    assert.equal(parse('b/NOTHEX').valid, false)
    assert.equal(parse('n/' + CID + '/abc').valid, true)
    assert.equal(parse('n/' + CID).valid, false)
    assert.equal(parse('c/Biology').valid, true)
    assert.equal(parse('zz/x').valid, false)
    assert.equal(groupOf('bp/' + CID), 'library')
    assert.equal(groupOf('c/Bio'), 'library')
    assert.equal(groupOf('n/' + CID + '/x'), 'notes-' + CID)
    assert.equal(groupOf('k/1'), 'cards')
    assert.equal(groupOf('wd/ws1/d1'), 'ws-ws1')
    assert.equal(groupOf('o/' + CID), 'outlines')
    assert.equal(newer({ t: 2, by: 'a' }, { t: 1, by: 'z' }), true)
    assert.equal(newer({ t: 1, by: 'b' }, { t: 1, by: 'a' }), true)
})

test('merges every device, renames and writes only its own folder', async () => {
    const drive = memoryDrive({
        'devices/1111111111111111/library.json': JSON.stringify({ format: 1, device: '1111111111111111', entries: {
            ['b/' + CID]: [{ title: 'Biology', author: 'Campbell', format: 'epub', added: 5 }, 10, '1111111111111111'],
            ['bp/' + CID]: [{ location: 'epubcfi(/6/4)', progress: 0.2 }, 10, '1111111111111111'],
            'c/Bio': [true, 10, '1111111111111111'],
            ['bc/' + CID]: [['Bio'], 10, '1111111111111111'],
        } }),
        'devices/1111111111111111/device.json': JSON.stringify({ name: 'desk', system: 'Arch', lastSync: 7 }),
        'devices/2222222222222222/library.json': JSON.stringify({ format: 1, device: '2222222222222222', entries: {
            ['bp/' + CID]: [{ location: 'epubcfi(/6/8)', progress: 0.5 }, 20, '2222222222222222'],
            'c/Gone': [null, 20, '2222222222222222'],
        } }),
        'devices/notadevice/library.json': '{}',
    })
    const phone = new Folder(drive, 'ffffffffffffffff')
    await phone.pull()
    let [b] = Books.books(phone)
    assert.equal(b.title, 'Biology')
    assert.equal(b.location, 'epubcfi(/6/8)')       // the newer place
    assert.deepEqual(b.collections, ['Bio'])
    assert.deepEqual(Books.collections(phone), ['Bio'])   // the deleted one stays deleted
    assert.deepEqual(phone.devices.map(d => d.name), ['desk'])

    assert.equal(Books.rename(phone, CID, ' My Biology ', 'Me'), true)
    assert.equal(Books.rename(phone, CID, '', 'Me'), false)
    Books.saveProgress(phone, CID, 'epubcfi(/6/10)', 0.6)
    Books.setCollections(phone, CID, ['School', 'Bio'])
    assert.equal(await phone.push(), 1)
    assert.equal(phone.dirty.size, 0)

    const written = JSON.parse(drive.files.get('devices/ffffffffffffffff/library.json'))
    assert.equal(written.format, 1)
    assert.equal(written.device, 'ffffffffffffffff')
    const about = written.entries['b/' + CID]
    assert.deepEqual(about[0], { title: 'My Biology', author: 'Me', format: 'epub', added: 5, edited: true })
    assert.equal(about[2], 'ffffffffffffffff')
    assert.ok(about[1] > 10)
    assert.deepEqual(written.entries['bc/' + CID][0], ['Bio', 'School'])
    assert.equal(written.entries['c/School'][0], true)
    assert.ok(written.entries['c/Gone'])                   // tombstones travel on
    assert.equal(JSON.parse(drive.files.get('devices/ffffffffffffffff/device.json')).name, 'iPhone')
    // Nothing else was touched.
    assert.equal([...drive.files.keys()].filter(p => p.startsWith('devices/1111')).length, 2)

    // Unchanged files aren't read again; kept state comes back.
    drive.reads = 0
    await phone.pull()
    assert.equal(drive.reads, 2)   // device.json, and our own new library.json
    const again = new Folder(drive, 'ffffffffffffffff')
    again.restore(JSON.parse(JSON.stringify(phone.save())))
    ;[b] = Books.books(again)
    assert.equal(b.title, 'My Biology')
    assert.equal(b.edited, true)

    // A phone that lost everything gets its own changes back from the folder.
    const fresh = new Folder(drive, 'ffffffffffffffff')
    await fresh.pull()
    assert.equal(Books.book(fresh, CID).title, 'My Biology')
})

test('a change wins even with a slow clock, and a newer format is noticed', async () => {
    const future = Date.now() + 3600e3
    const drive = memoryDrive({
        'devices/1111111111111111/library.json': JSON.stringify({ format: 1, device: '1111111111111111', entries: {
            ['bf/' + CID]: [true, future, '1111111111111111'],
        } }),
        'devices/3333333333333333/cards.json': JSON.stringify({ format: 2, device: '3333333333333333', entries: {} }),
    })
    const phone = new Folder(drive, 'ffffffffffffffff')
    await phone.pull()
    assert.equal(phone.newerFormat, true)
    Books.setFinished(phone, CID, false)
    assert.equal(phone.merged.get('bf/' + CID).v, null)
    assert.ok(phone.merged.get('bf/' + CID).t > future)
})
