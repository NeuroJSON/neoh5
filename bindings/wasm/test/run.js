/*
 * Tests of NeoH5 in WebAssembly with Node.js. test.py runs them, and compares with h5py.
 *   node run.js dump OUT.json FILE...    all that is in each file, opened whole and in parts
 *   node run.js api DIRECTORY            makes files in DIRECTORY, and checks the interface
 * NEOH5_THREADS=1: the build with threads
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
'use strict';
const fs = require('fs'), http = require('http'), path = require('path');
const neoh5 = require('../dist/neoh5-api.js');
const threads = process.env.NEOH5_THREADS === '1';
let checks = 0, wrong = 0;

function ok(name, good) {
    checks++;
    if (!good) {
        wrong++;
        console.log('FAILED: ' + name);
    }
}
function fails(name, f, text) {
    try {
        f();
        ok(name + ': no error', false);
    } catch (e) {
        ok(name + ': ' + e.message, e.name === 'NeoH5Error' && (!text || e.message.includes(text)));
    }
}
async function rejects(name, p, text) {
    try {
        await p;
        ok(name + ': no error', false);
    } catch (e) {
        ok(name + ': ' + e.message, !text || e.message.includes(text));
    }
}
const same = (a, b) => JSON.stringify(plain(a)) === JSON.stringify(plain(b));

/** a value for JSON */
function plain(v) {
    if (typeof v === 'bigint') return { big: String(v) };
    if (typeof v === 'number' && !Number.isFinite(v)) return { num: String(v) };
    if (v instanceof neoh5.NDArray) {
        const d = v.data, o = { dtype: v.dtype, shape: v.shape };
        if (ArrayBuffer.isView(d)) o.bytes = Buffer.from(d.buffer, d.byteOffset, d.byteLength).toString('base64');
        else if (Array.isArray(d)) o.list = d.map(plain);
        else o.fields = plain(d);
        return o;
    }
    if (ArrayBuffer.isView(v)) return plain(new neoh5.NDArray(v));
    if (Array.isArray(v)) return v.map(plain);
    if (v && typeof v === 'object') return Object.fromEntries(Object.entries(v).map(([k, x]) => [k, plain(x)]));
    return v;
}

/** everything in a file; f: a File or a RemoteFile */
async function dump(f) {
    const all = {};
    const visit = async (n, at, depth) => {
        const attrs = typeof n.attrs === 'function' ? await n.attrs() : n.attrs;
        const o = all[at || '/'] = { attrs: plain(attrs) };
        if (n.read) {
            Object.assign(o, { shape: n.shape, maxshape: n.maxshape, chunks: n.chunks, dtype: n.dtype });
            try {
                o.value = plain(await n.read());
            } catch (e) {
                o.error = e.message;
            }
        } else if (n.keys) {
            o.keys = await n.keys();
            for (const k of depth < 6 ? o.keys : []) {
                let m;
                try {
                    m = await n.get(k);
                } catch (e) {
                    all[at + '/' + k] = { error: e.message };
                    continue;
                }
                await visit(m, at + '/' + k, depth + 1);
            }
        }
    };
    await visit(f, '', 0);
    return all;
}
const parts = (b, log) => ({
    size: b.length,
    read: async (at, n) => {
        if (log) log.push([at, n]);
        return b.subarray(at, at + n);
    }
});

async function dumpFiles(h5, out, files) {
    const all = {};
    for (const name of files) {
        const b = fs.readFileSync(name);
        let f = h5.open(name);                  // on the disk, so links to other files are found
        const whole = all[name] = await dump(f);
        f.close();
        f = h5.open(b, { name: path.basename(name) });
        const memory = await dump(f);
        f.close();
        const links = /virtual|links|extern/.test(name) || JSON.stringify(whole) !== JSON.stringify(memory);
        // in parts of a few hundred bytes, every read misses something at first
        for (const pageSize of [300, 65536]) {
            const r = await h5.openRemote(parts(b), { pageSize, cacheBytes: 20000 });
            const got = await dump(r);
            await r.close();
            const bad = Object.keys(memory).filter((k) => JSON.stringify(got[k]) !== JSON.stringify(memory[k]));
            ok(name + ' in parts of ' + pageSize + ': ' + bad.slice(0, 3).map((k) => k + ' ' + JSON.stringify(got[k]).slice(0, 300) + '\n not ' + JSON.stringify(memory[k]).slice(0, 300)).join('\n'), !bad.length);
        }
        h5.remove(path.basename(name));
        if (links) console.log('note: ' + path.basename(name) + ' needs other files');
    }
    fs.writeFileSync(out, JSON.stringify(all));
}

function write(h5, name) {
    const f = h5.create(name), h = /\.h5$/.test(name), N = h5.NDArray;
    const x = Float64Array.from({ length: 24 }, (_, i) => i * 1.5), image = new Uint16Array(60 * 50 * 40).map((_, i) => (i * 7) % 1000);
    f.setAttr('title', 'a file \u03b1\u03b2');
    f.create('a/b/x', x, { shape: [2, 3, 4] }).setAttr('unit', 'mm').setAttr('count', 7, 'int32').setAttr('size', [1, 2, 3]);
    f.create('image', image, { shape: [60, 50, 40], chunks: [16, 16, 16], compression: 'gzip', shuffle: true });
    f.create('scalar', 2.5);
    f.create('text', 'h\u00e9llo');
    f.create('words', ['a', '', 'bcd']);
    f.create('grid', [[1, 2, 3], [4, 5, 6]], { dtype: 'int16' });
    f.create('yes', true);
    f.create('flags', [true, false, true]);
    f.create('big', [1n, -2n, 9007199254740993n]);
    f.create('huge', 18446744073709551615n);
    f.create('z', new N(Float32Array.of(1, 2, 3, 4), [2], 'complex64'));
    f.create('z2', new N(Float64Array.of(1, 2, 3, 4), [2], 'complex128'), { nativeComplex: true });
    f.create('i8', Int8Array.of(-1, 5));
    f.create('u32', Uint32Array.of(4294967295));
    f.create('half', Float32Array.of(0.5, 2), { dtype: 'float16' });
    const g = f.create('grows', null, { shape: [0, 3], maxshape: [null, 3], chunks: [4, 3], dtype: 'float32', fillvalue: -1 });
    g.resize([5, 3]);
    g.write(Float32Array.of(1, 2, 3), [1]);
    g.write(9, [[2, 4], 0]);
    f.create('level', x, { compression: 9, chunks: [10], fletcher32: true });
    if (h) f.create('lzf', x, { compression: 'lzf', chunks: [8] });
    f.link('again', f.get('a/b/x'));
    f.link('soft', '/a/b/x');
    f.link('far', '/x', 'other.h5');
    f.group('empty/group');
    f.create('gone', 1);
    f.delete('gone');
    f.setAttr('gone', 1);
    f.deleteAttr('gone');
    return f;
}

function verify(f, name, h5) {
    const g = (k) => f.get(k).read(), t = (k, good) => ok(name + ': ' + k, good);
    t('title', f.attrs.title === 'a file \u03b1\u03b2' && Object.keys(f.attrs).length === 1);
    const d = f.get('/a/b/x');
    t('x', same(d.shape, [2, 3, 4]) && d.dtype === 'float64' && d.chunks === null && d.name === '/a/b/x' && d.read().data[23] === 34.5);
    t('its attributes', d.attrs.unit === 'mm' && d.attrs.count === 7 && same(d.attrs.size.data, Float64Array.of(1, 2, 3)) && d.attr('unit') === 'mm');
    t('an element', d.read([1, 2, 3]) === 34.5 && d.read([-1, -1, -1]) === 34.5);
    const s = d.read([null, 1, [0, 4, 2]]);
    t('a part', same(s.shape, [2, 2]) && same(Array.from(s.data), [6, 9, 24, 27]));
    t('ends counted from the end', same(Array.from(d.read([0, 0, [-3, -1]]).data), [1.5, 3]));
    t('nothing', same(d.read([null, [2, 2]]).shape, [2, 0, 4]));
    const i = f.get('image'), p = i.read([7, [3, 40, 9], 5]);
    t('chunks', same(i.chunks, [16, 16, 16]) && i.read().data.every((v, k) => v === (k * 7) % 1000)
        && p.data.every((v, k) => v === ((7 * 2000 + (3 + 9 * k) * 40 + 5) * 7) % 1000) && p.data.length === 5);
    t('scalar', g('scalar') === 2.5 && same(f.get('scalar').shape, []));
    t('text', g('text') === 'h\u00e9llo' && same(g('words').data, ['a', '', 'bcd']));
    t('grid', f.get('grid').dtype === 'int16' && same(Array.from(g('grid').data), [1, 2, 3, 4, 5, 6]) && same(f.get('grid').shape, [2, 3]));
    t('true', g('yes') === true && f.get('flags').dtype === 'bool' && same(Array.from(g('flags').data), [1, 0, 1]));
    t('64-bit integers', g('big').data[2] === 9007199254740993n && g('huge') === 18446744073709551615n && f.get('big').read([0]) === 1);
    t('complex', g('z').dtype === 'complex64' && same(Array.from(g('z').data), [1, 2, 3, 4]) && g('z2').dtype === 'complex128' && same(g('z2').shape, [2]));
    t('small types', g('i8').data[0] === -1 && g('u32').data[0] === 4294967295 && same(Array.from(g('half').data), [0.5, 2]));
    const w = f.get('grows');
    t('growing', same(w.shape, [5, 3]) && same(w.maxshape, [null, 3]) && same(Array.from(w.read().data), [-1, -1, -1, 1, 2, 3, 9, -1, -1, 9, -1, -1, -1, -1, -1]));
    t('level', same(g('level').data, d.read().data) && (!f.has('lzf') || same(g('lzf').data, d.read().data)));
    t('links', g('again').data[1] === 1.5 && g('soft').data[1] === 1.5 && f.has('soft') && !f.has('far') && !f.has('gone'));
    t('members', same(f.keys().filter((k) => k[0] === 's'), ['scalar', 'soft']) && same(f.get('empty').keys(), ['group']));
    fails('a missing object', () => f.get('nothing'));
    fails('a missing attribute', () => d.attr('nothing'));
    fails('an index outside', () => d.read([2]), 'outside');
    fails('too many dimensions', () => d.read([0, 0, 0, 0]), 'dimensions');
    fails('a closed object', () => {
        const c = f.get('image');
        c.close();
        c.read();
    }, 'closed');
    if (h5) fails('a file that is only read', () => f.create('new', 1));
}

async function api(h5, dir) {
    for (const name of ['js.h5', 'js.pmat']) {
        const f = write(h5, name);
        verify(f, name + ', just written');
        const b = f.bytes();
        fs.writeFileSync(path.join(dir, name), b);
        f.get('a/b/x').write(0, [0, 0, 0]);             // bytes() gave a copy
        f.close();
        fails('bytes of a closed file', () => f.bytes(), 'closed');
        f.close();
        let r = h5.open(b);
        verify(r, name + ', from memory', h5);
        r.close();
        r = h5.open(path.join(dir, name));
        verify(r, name + ', from the disk', h5);
        r.close();
        // changed in memory, and on the disk
        const c = h5.open(b.buffer.slice(b.byteOffset, b.byteOffset + b.length), { mode: 'r+' });
        c.get('a/b/x').write(Float64Array.of(-5), [1, 1, 1]);
        c.create('added', 'later');
        const e = h5.open(c.bytes());
        ok(name + ': changed in memory', e.get('a/b/x').read([1, 1, 1]) === -5 && e.get('added').read() === 'later' && e.get('a/b/x').read([1, 2, 3]) === 34.5);
        e.close();
        c.close();
        const disk = path.join(dir, 'changed_' + name);
        fs.copyFileSync(path.join(dir, name), disk);
        const q = h5.open(disk, { mode: 'r+' });
        q.get('a/b/x').write(Float64Array.of(-5), [1, 1, 1]);
        q.close();
        const made = h5.create(path.join(dir, 'made_' + name));
        made.create('x', Int32Array.of(1, 2, 3));
        made.close();
        // objects copied between the formats
        const src = h5.open(b), dst = h5.create(name === 'js.h5' ? 'copy.pmat' : 'copy.h5');
        for (const k of ['a', 'image', 'words', 'flags', 'z', 'grows']) h5.copy(src.get(k), dst, k);
        fs.writeFileSync(path.join(dir, name === 'js.h5' ? 'copy.pmat' : 'copy.h5'), dst.bytes());
        ok(name + ': copied', dst.get('a/b/x').attrs.unit === 'mm' && same(dst.get('image').read(), src.get('image').read()) && same(dst.get('words').read(), src.get('words').read()));
        src.close();
        dst.close();
    }

    // files that name others
    const a = h5.create('a.h5');
    a.create('x', Float64Array.of(1, 2, 3));
    const b = h5.create('b.h5');
    b.link('far', '/x', 'a.h5');
    const fa = h5.open(a.bytes(), { name: 'a.h5' }), fb = h5.open(b.bytes(), { name: 'b.h5' });
    ok('a link to another file', same(Array.from(fb.get('far').read().data), [1, 2, 3]));
    [a, b, fa, fb].forEach((f) => f.close());
    h5.remove('a.h5');
    h5.remove('b.h5');
    ok('no file is left in memory', h5.M.FS.readdir('/h5').length === 2);

    // what is refused
    const f = h5.create('refused.h5');
    fails('not a file', () => h5.open(new Uint8Array(100)));
    fails('an empty file', () => h5.open(new Uint8Array(0)));
    fails('no source', () => h5.open(5), 'ArrayBuffer');
    fails('a missing file', () => h5.open('/no/such/file.h5'), 'cannot open');
    fails('a wrong mode', () => h5.open(new Uint8Array(1), { mode: 'w' }), 'mode');
    fails('lists of several lengths', () => f.create('x', [[1, 2], [3]]), 'length');
    fails('a mixed list', () => f.create('x', [1, 'a']), 'kinds');
    fails('a shape that does not fit', () => f.create('x', Float64Array.of(1, 2), { shape: [3] }), 'fit');
    fails('no shape', () => f.create('x', null), 'shape');
    fails('an unknown type', () => f.create('x', null, { shape: [1], dtype: 'int7' }), 'int7');
    fails('an unknown compression', () => f.create('x', [1], { compression: 'brotli' }), 'compression');
    fails('chunks of another rank', () => f.create('x', [1], { chunks: [1, 1] }), 'dimensions');
    fails('an object as a value', () => f.create('x', { a: 1 }), 'stored');
    fails('undefined as a value', () => f.setAttr('x', undefined), 'stored');
    fails('too many values', () => f.create('y', [1, 2, 3]).write([1, 2]), 'values');
    fails('a null character', () => f.setAttr('x', 'a\0b'), 'null character');
    fails('more than the memory', () => f.create('wide', null, { shape: [1 << 20, 1 << 20], chunks: [1024, 1024] }).read(), 'memory');
    ok('and a part of it', f.get('wide').read([5, [0, 3]]).data.length === 3);
    f.close();
    fails('a dataset of a closed file', () => f.get('y'), 'closed');

    // memory: many reads leave nothing behind
    const m = h5.create('m.h5'), big = m.create('x', new Float64Array(1 << 20));
    for (let i = 0; i < 20; i++) big.read();
    const heap = h5.M.wasmMemory.buffer.byteLength;
    for (let i = 0; i < 200; i++) {
        big.read();
        m.setAttr('a', ['some', 'text']);
        m.attrs;
    }
    ok('memory is given back', h5.M.wasmMemory.buffer.byteLength === heap);
    m.close();

    // several calls that use threads in one turn of the event loop
    const t = h5.create('threads.h5'), v = new Float64Array(1 << 21).map((_, i) => i % 1000);
    for (let i = 0; i < 6; i++) {
        t.create('x' + i, v, { chunks: [1 << 17], compression: 'gzip', shuffle: true });
        ok('threads ' + i, t.get('x' + i).read().data.every((y, k) => y === v[k]));
    }
    const packed = t.bytes();
    t.close();
    await remote(h5, packed, v);
}

/** files read in parts */
async function remote(h5, packed, v) {
    const log = [], r = await h5.openRemote(parts(packed, log));
    const d = await r.get('x3');
    ok('in parts: what is known', same(d.shape, [1 << 21]) && d.dtype === 'float64' && same(d.chunks, [1 << 17]) && same(await r.keys(), ['x0', 'x1', 'x2', 'x3', 'x4', 'x5']));
    const before = log.length, part = await d.read([[1 << 18, (1 << 18) + 1000]]);
    ok('in parts: one chunk, ' + (log.length - before) + ' requests, ' + r.stats.bytes + ' of ' + packed.length + ' bytes', part.data.every((y, k) => y === v[(1 << 18) + k]) && log.length - before <= 2 && r.stats.bytes < packed.length / 3);
    const all = await Promise.all([d.read(), r.get('x1').then((e) => e.read([5])), r.has('x9'), r.attrs()]);
    ok('in parts: calls at the same time', all[0].data.every((y, k) => y === v[k]) && all[1] === 5 && all[2] === false && same(all[3], {}));
    await rejects('in parts: a missing object', r.get('x9'));
    await rejects('in parts: an index outside', d.read([-5e6]), 'outside');
    await r.close();
    await rejects('in parts: closed', d.read(), 'closed');
    await rejects('in parts: not a file', h5.openRemote(parts(new Uint8Array(200000))));
    await rejects('in parts: a source that fails', h5.openRemote({ size: 100, read: () => Promise.reject(new Error('lost')) }), 'lost');
    await rejects('in parts: a source that gives too little', h5.openRemote({ size: 100, read: async () => new Uint8Array(3) }), '3 bytes');

    // rows of an array without chunks: only what they need
    const f = h5.create('rows.h5');
    f.create('x', new Float32Array(4096 * 1024).map((_, i) => i % 5003), { shape: [4096, 1024] });
    const b = f.bytes(), few = [];
    f.close();
    const c = await h5.openRemote(parts(b, few), { pageSize: 4096 }), x = await c.get('x'), n = few.length;
    const col = await x.read([[0, 4096, 1024], 7]);
    ok('in parts: a few rows', same(Array.from(col.data), [0, 1, 2, 3].map((i) => (i * 1024 * 1024 + 7) % 5003)) && few.length - n <= 4);
    await c.close();

    if (typeof Blob !== 'undefined') {
        const o = await h5.openRemote(new Blob([packed]));
        ok('a Blob', (await (await o.get('x0')).read([1999])) === 999);
        await o.close();
    }
    if (typeof fetch === 'undefined') return console.log('note: no fetch in this Node.js');
    let mode = 'range', tag = '"1"';
    const server = http.createServer((q, a) => {
        const m = /bytes=(\d+)-(\d+)/.exec(q.headers.range || '');
        if (q.url === '/none') {
            a.writeHead(404);
            return a.end();
        }
        if (!m || mode === 'whole') {
            a.writeHead(200, { 'Content-Length': packed.length });
            return a.end(packed);
        }
        const s = Number(m[1]), e = Math.min(packed.length, Number(m[2]) + 1);
        const head = { 'Content-Length': e - s, ETag: tag };
        if (mode === 'range') head['Content-Range'] = 'bytes ' + s + '-' + (e - 1) + '/' + packed.length;
        a.writeHead(206, head);
        a.end(packed.subarray(s, e));
    });
    await new Promise((go) => server.listen(0, '127.0.0.1', go));
    const url = 'http://127.0.0.1:' + server.address().port + '/';
    for (mode of ['range', 'whole', 'hidden']) {
        const o = await h5.openRemote(url + 'x.h5');
        ok('a URL, ' + mode, (await (await o.get('x5')).read([1999])) === 999 && (mode !== 'range' || o.stats.bytes < packed.length / 2));
        await o.close();
    }
    mode = 'range';
    await rejects('a URL that is not there', h5.openRemote(url + 'none'), '404');
    const o = await h5.openRemote(url + 'x.h5'), y = await o.get('x2');
    tag = '"2"';
    await rejects('a file that changes', y.read(), 'changed');
    await o.close();
    server.close();
    if (server.closeAllConnections) server.closeAllConnections();
}

(async () => {
    const h5 = await neoh5.init({ threads }), [what, out, ...files] = process.argv.slice(2);
    if (what === 'dump') await dumpFiles(h5, out, files);
    else if (what === 'api') await api(h5, out);
    else throw new Error('usage: run.js dump OUT FILE... | api DIRECTORY');
    console.log(what + ': ' + checks + ' checks, ' + wrong + ' wrong');
    process.exit(wrong ? 1 : 0);
})().catch((e) => {
    console.log(e);
    process.exit(1);
});
