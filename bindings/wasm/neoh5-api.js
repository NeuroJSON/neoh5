/*
 * neoh5-api.js - HDF5 and JData (.pmat) files in JavaScript: NeoH5 in WebAssembly, for browsers and Node.js
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 *
 *     const h5 = await neoh5.init();                     // or { threads: true }
 *     const f = h5.open(bytes);                          // an ArrayBuffer or Uint8Array; in Node.js also a path
 *     const d = f.get('group/image');
 *     d.shape; d.attrs.unit; d.read([5, [0, 10], null]); // an NDArray: { data, shape, dtype }
 *     const r = await h5.openRemote(url);                // a URL or File, read in parts
 *     const g = h5.create('new.h5');                     // or 'new.pmat'
 *     g.create('a/b', new Float32Array(6), { shape: [2, 3], compression: 'gzip' });
 *     const out = g.bytes();
 *
 * In a browser, load neoh5.js (or neoh5-mt.js) before this file. README.md describes the interface.
 */
(function (root, factory) {
    if (typeof module === 'object' && module.exports) {
        module.exports = factory((mt) => require(mt ? './neoh5-mt.js' : './neoh5.js'));
    } else {
        root.neoh5 = factory((mt) => (mt ? root.createNeoH5Mt : root.createNeoH5));
    }
})(typeof self !== 'undefined' ? self : this, function (factoryOf) {
    'use strict';

    // type classes and predefined types (neoh5.h)
    const INT = 0, FLOAT = 1, STRING = 3, BITS = 4, OPAQUE = 5, RECORD = 6, REF = 7, ENUM = 8, LIST = 9, ARRAY = 10, COMPLEX = 11;
    const GROUP = 2, TYPE = 3, DATASET = 5;
    const P = (k) => 0x30000000000n + BigInt(k);
    const PREDEFINED = { int8: P(1), uint8: P(2), int16: P(3), uint16: P(4), int32: P(5), uint32: P(6), int64: P(7), uint64: P(8),
        float32: P(9), float64: P(10), string: P(11) };
    const UNLIMITED = 0xffffffffffffffffn;
    const ARRAYS = { int8: Int8Array, uint8: Uint8Array, int16: Int16Array, uint16: Uint16Array, int32: Int32Array, uint32: Uint32Array,
        int64: BigInt64Array, uint64: BigUint64Array, float32: Float32Array, float64: Float64Array, bool: Uint8Array };
    const isNode = typeof process === 'object' && !!process.versions && !!process.versions.node;

    class NeoH5Error extends Error {
        constructor(message) {
            super(message);
            this.name = 'NeoH5Error';
        }
    }

    const product = (s) => s.reduce((a, b) => a * b, 1);

    function dtypeOf(a) {
        for (const k in ARRAYS) {
            if (k !== 'bool' && a instanceof ARRAYS[k]) return k;
        }
        if (a instanceof Uint8ClampedArray) return 'uint8';
        if (typeof Float16Array !== 'undefined' && a instanceof Float16Array) return 'float16';
        return null;
    }

    /** N-D data in row-major order. data: a typed array; an Array for strings and lists; for records an object
     *  with an NDArray for each member. Complex numbers are pairs of a real and an imaginary part in data */
    class NDArray {
        constructor(data, shape, dtype) {
            this.data = data;
            this.dtype = dtype || (Array.isArray(data) ? 'string' : dtypeOf(data));
            const n = data.length / (/^complex/.test(this.dtype) ? 2 : 1);
            this.shape = shape ? Array.from(shape, Number) : [n];
            if (data.length !== undefined && product(this.shape) !== n) {
                throw new NeoH5Error('the shape ' + JSON.stringify(this.shape) + ' does not fit ' + n + ' elements');
            }
        }
    }

    /** the library. options: threads (true, or their number), locateFile (Emscripten's: where the .wasm file is),
     *  module (the function that neoh5.js defines, where it is not found by itself) */
    async function init(options) {
        const o = options || {};
        const factory = o.module || factoryOf(!!o.threads);
        if (typeof factory !== 'function') {
            throw new NeoH5Error((o.threads ? 'neoh5-mt.js' : 'neoh5.js') + ' is not loaded');
        }
        const h5 = new Library(await factory(o.locateFile ? { locateFile: o.locateFile } : {}));
        if (typeof o.threads === 'number') h5.threads(o.threads);
        return h5;
    }

    class Library {
        constructor(M) {
            this.M = M;
            this.NDArray = NDArray;
            this.NeoH5Error = NeoH5Error;
            this._files = 0;
            this._text = new TextDecoder();
            this._utf8 = new TextEncoder();
            M.FS.mkdir('/h5');
            M._neoh5_H5Eset_auto2(0n, 0, 0);        // errors are thrown, and not printed too
            this.version = this._str(M._nh5_version());
            this._gone = typeof FinalizationRegistry === 'undefined' ? null
                : new FinalizationRegistry(({ file, id }) => file._drop(id));
        }

        // ---- memory of the library
        _u8() {
            return new Uint8Array(this.M.wasmMemory.buffer);
        }
        _view() {
            return new DataView(this.M.wasmMemory.buffer);
        }
        _alloc(n) {
            const p = n < 4294967296 ? this.M._malloc(Math.max(1, n)) >>> 0 : 0;
            if (!p) throw new NeoH5Error('not enough memory for ' + n + ' bytes');
            return p;
        }
        _str(p) {
            p >>>= 0;
            if (!p) return '';
            const b = this._u8();
            return this._text.decode(b.slice(p, b.indexOf(0, p)));
        }
        /** run f with an allocator whose memory is freed afterwards */
        _with(f) {
            const all = [], types = [];
            const put = (bytes) => {
                const p = this._alloc(bytes.length);
                all.push(p);
                this._u8().set(bytes, p);
                return p;
            };
            const mem = {
                put,
                size: (n) => {
                    const p = this._alloc(n);
                    all.push(p);
                    return p;
                },
                str: (s) => {
                    s = String(s);
                    if (s.includes('\0')) throw new NeoH5Error('a name or text cannot hold a null character');
                    return put(this._utf8.encode(s + '\0'));
                },
                u64: (v) => (v ? put(new Uint8Array(BigUint64Array.from(v, (x) => (x === null ? UNLIMITED : BigInt(x))).buffer)) : 0),
                type: (h) => {
                    types.push(this._ck(h));
                    return h;
                }
            };
            try {
                return f(mem);
            } finally {
                types.forEach((h) => this.M._nh5_close(h));
                all.forEach((p) => this.M._free(p));
            }
        }
        /** the result of a call, or its error */
        _ck(r) {
            if (r < 0) throw new NeoH5Error(this._str(this.M._nh5_errmsg()));
            return r;
        }

        // ---- files
        /** open a file: its bytes, or a path in Node.js. options: mode ('r', or 'r+' to change it), and name, by which
         *  links and virtual datasets in other files find it */
        open(source, options) {
            const o = options || {}, mode = o.mode || 'r';
            if (mode !== 'r' && mode !== 'r+') throw new NeoH5Error("the mode is 'r' or 'r+'; create makes a new file");
            if (typeof source === 'string') return new File(this, this._disk(source), mode, false);
            const made = this._place(o.name);
            this.M.FS.writeFile(made, bytesOf(source));
            return this._made(made, mode, !o.name);
        }
        /** a new file, in memory: JData if the name ends in .pmat, else HDF5. bytes() gives its content.
         *  In Node.js, a name with a directory ('./a.h5') is a file on the disk */
        create(name) {
            const disk = isNode && /[/\\]/.test(name || '');
            return disk ? new File(this, this._disk(name), 'w', false) : this._made(this._place(name || 'file.h5', true), 'w', true);
        }
        _made(path, mode, temporary) {
            try {
                return new File(this, path, mode, temporary);
            } catch (e) {
                this.M.FS.unlink(path);
                throw e;
            }
        }
        /** read a URL, a File or Blob, or an object { size, read(offset, length) -> Promise of bytes } in parts.
         *  options: pageSize, cacheBytes, fetch (the options of fetch, such as headers) */
        async openRemote(source, options) {
            const f = new RemoteFile(this, await remoteSource(source, options || {}), options || {});
            await f._open();
            return f;
        }
        /** forget a file that was opened with a name */
        remove(name) {
            this.M.FS.unlink('/h5/' + plain(name));
        }
        /** copy an object, with all that is in it, to a group of the same or another file, in either format */
        copy(node, group, name) {
            const d = node.id, g = group.id;
            return this._with((m) => void this._ck(this.M._neoh5_H5Ocopy(d, m.str('.'), g, m.str(name), 0n, 0n)));
        }
        /** the number of threads, 0 for automatic (only the build with threads has more than one) */
        threads(n) {
            this.M._nh5_set_threads(n | 0);
        }
        /** the memory in bytes for the decoded chunks of each file */
        cache(bytes) {
            this.M._nh5_set_cache(BigInt(bytes));
        }
        _place(name, fresh) {
            if (!name || fresh) {
                const dir = '/h5/' + ++this._files;
                this.M.FS.mkdir(dir);
                return dir + '/' + plain(name || 'file');
            }
            return '/h5/' + plain(name);
        }
        _disk(path) {
            if (!isNode) throw new NeoH5Error('a path can be opened in Node.js only: use the bytes of the file, or openRemote');
            const FS = this.M.FS, full = require('path').resolve(path), root = /^[A-Za-z]:/.test(full) ? full.slice(0, 2) : '';
            const at = '/disk' + root.replace(':', '');
            if (!FS.analyzePath(at).exists) {
                FS.mkdir(at);
                FS.mount(this.M.NODEFS, { root: root + '/' }, at);
            }
            return at + full.slice(root.length).replace(/\\/g, '/');
        }

        // ---- types
        /** the type in memory that a stored type is read as (the caller closes h), described for decode */
        _plan(m, h) {
            const M = this.M, p = m.size(296);
            this._ck(M._nh5_type_info(h, p));
            const v = this._view(), i32 = (o) => v.getInt32(p + o, true);
            const cls = i32(0), size = v.getUint32(p + 4, true), signed = i32(8), n = i32(24);
            const t = { cls, size };
            if (cls === INT || cls === BITS) {
                const w = [1, 2, 4, 8].find((k) => k >= size);
                t.dtype = (signed && cls === INT ? 'int' : 'uint') + 8 * w;
                if (!w) return { cls: OPAQUE, size, dtype: 'opaque', h: m.type(M._nh5_type_native(h)) };
                t.size = w;
                t.h = cls === INT ? PREDEFINED[t.dtype] : m.type(M._nh5_type_native(h));
            } else if (cls === FLOAT) {
                t.size = size <= 4 ? 4 : 8;
                t.dtype = 'float' + 8 * t.size;
                t.h = PREDEFINED[t.dtype];
            } else if (cls === COMPLEX) {
                t.size = size <= 8 ? 8 : 16;
                t.dtype = 'complex' + 8 * t.size;
                t.h = m.type(M._nh5_type_complex(PREDEFINED['float' + 4 * t.size]));
            } else if (cls === ENUM) {
                const b = this._plan(m, m.type(M._nh5_type_base(h)));
                t.h = m.type(M._nh5_type_native(h));
                t.dtype = b.dtype;
                t.size = b.size;
                t.names = this._members(m, t.h, n, b);
                const k = Object.keys(t.names).sort().join();
                if (k === 'FALSE,TRUE' && t.size === 1 && t.names.FALSE === 0 && t.names.TRUE === 1) t.dtype = 'bool';
            } else if (cls === STRING) {
                t.dtype = 'string';
                t.variable = !!i32(16);
                t.pad = i32(288);
                t.h = m.type(M._nh5_type_native(h));
            } else if (cls === RECORD) {
                this._record(m, h, n, t);
            } else if (cls === LIST || cls === ARRAY) {
                const dims = [];
                for (let i = 0; i < i32(28) && cls === ARRAY; i++) dims.push(Number(v.getBigUint64(p + 32 + 8 * i, true)));
                const b = t.base = this._plan(m, m.type(M._nh5_type_base(h)));
                t.dims = dims;
                t.dtype = cls === LIST ? 'list' : b.dtype;
                t.size = cls === LIST ? 8 : b.size * product(dims);
                t.h = m.type(cls === LIST ? M._nh5_type_list(b.h) : M._nh5_type_array(b.h, dims.length, m.u64(dims)));
            } else {
                t.dtype = cls === REF ? 'reference' : 'opaque';
                t.h = m.type(M._nh5_type_native(h));
            }
            return t;
        }
        _members(m, h, n, base) {
            const name = m.size(65536), at = m.size(8), names = {};
            for (let i = 0; i < n; i++) {
                this._ck(this.M._nh5_type_field(h, i, name, 65536, 0, 0));
                this._ck(this.M._neoh5_H5Tget_member_value(h, i, at));
                const v = new ARRAYS[base.dtype](this._u8().slice(at, at + 8).buffer, 0, 1)[0];
                names[this._str(name)] = typeof v === 'bigint' && Number.isSafeInteger(Number(v)) ? Number(v) : v;
            }
            return names;
        }
        _record(m, h, n, t) {
            const M = this.M, name = m.size(65536), off = m.size(8), ft = m.size(8);
            t.fields = [];
            let at = 0;
            for (let i = 0; i < n; i++) {
                this._ck(M._nh5_type_field(h, i, name, 65536, off, ft));
                const f = this._plan(m, m.type(this._view().getBigInt64(ft, true)));
                f.name = this._str(name);
                f.at = at;
                at += Math.ceil(f.size / 8) * 8;
                t.fields.push(f);
            }
            const [a, b] = t.fields, pair = n === 2 && a.cls === FLOAT && b.cls === FLOAT && a.size === b.size;
            t.complex = pair && ((a.name === 'r' && b.name === 'i') || (a.name === 'real' && b.name === 'imag'));
            if (t.complex) b.at = a.size;
            t.size = t.complex ? 2 * a.size : Math.max(1, at);
            t.dtype = t.complex ? 'complex' + 16 * a.size : 'record';
            t.h = m.type(M._nh5_type_record(t.size));
            for (const f of t.fields) this._ck(M._nh5_type_add_field(t.h, m.str(f.name), f.at, f.h));
        }

        /** n elements of the plan t at p, step bytes apart, as an NDArray of this shape */
        _decode(t, p, n, step, shape) {
            const buffer = this.M.wasmMemory.buffer;
            if (t.cls === RECORD && !t.complex) {
                const data = {};
                for (const f of t.fields) data[f.name] = this._decode(f, p + f.at, n, step, shape);
                return Object.assign(Object.create(NDArray.prototype), { data, dtype: 'record', shape });
            }
            if (t.cls === ARRAY) {
                const k = product(t.dims), b = t.base;
                if (step === t.size) return this._decode(b, p, n * k, b.size, shape.concat(t.dims));
                return this._decode(b, this._pack(p, n, step, t.size), n * k, b.size, shape.concat(t.dims));
            }
            let data;
            if (t.cls === STRING || t.cls === LIST) {
                const v = this._view();
                data = new Array(n);
                for (let i = 0, q = p; i < n; i++, q += step) {
                    if (t.cls === LIST) {
                        const len = v.getUint32(q, true);
                        const one = len ? this._decode(t.base, v.getUint32(q + 4, true), len, t.base.size, [len]) : null;
                        data[i] = one ? (one.data.length === len && one.dtype !== 'record' ? one.data : one) : new (ARRAYS[t.base.dtype] || Array)(0);
                    } else {
                        data[i] = t.variable ? this._str(v.getUint32(q, true)) : this._fixed(q, t);
                    }
                }
            } else {
                const size = t.size;
                const packed = step === size ? null : this._pack(p, n, step, size);
                const A = ARRAYS[t.dtype] || (/^complex/.test(t.dtype) ? (size === 8 ? Float32Array : Float64Array) : Uint8Array);
                const k = n * size / A.BYTES_PER_ELEMENT;
                data = new A(k);
                new Uint8Array(data.buffer).set(packed === null ? new Uint8Array(buffer, p, n * size) : this._u8().subarray(packed, packed + n * size));
            }
            const r = Object.create(NDArray.prototype);
            r.data = data;
            r.dtype = t.dtype;
            r.shape = shape;
            if (t.cls === OPAQUE || t.cls === REF) r.itemSize = t.size;
            return r;
        }
        /** the elements moved together: a copy that lives until the read that needs it ends */
        _pack(p, n, step, size) {
            const o = this._alloc(n * size), b = this._u8();
            this._scratch.push(o);
            for (let i = 0; i < n; i++) b.copyWithin(o + i * size, p + i * step, p + i * step + size);
            return o;
        }
        _fixed(p, t) {
            const b = this._u8().slice(p, p + t.size);
            let n = b.length;
            if (t.pad === 0) {
                n = b.indexOf(0) < 0 ? n : b.indexOf(0);
            } else {
                const c = t.pad === 2 ? 32 : 0;
                while (n && b[n - 1] === c) n--;
            }
            return this._text.decode(b.subarray(0, n));
        }

        /** the values of a dataset or an attribute, or a part of them */
        _read(id, sel) {
            const M = this.M;
            return this._with((m) => {
                const dims = m.size(256), rank = this._ck2(M._nh5_shape(id, dims, 0));
                if (rank === -2) return null;
                const shape = this._numbers(dims, rank), box = region(sel, shape);
                const t = this._plan(m, m.type(M._nh5_type_of(id))), n = product(box.count), p = m.size(n * t.size);
                this._u8().fill(0, p, p + n * t.size);
                this._ck(M._nh5_read(id, t.h, m.u64(box.start), m.u64(box.count), m.u64(box.step), p));
                this._scratch = [];
                try {
                    const a = this._decode(t, p, n, t.size, box.shape);
                    return rank === 0 || (sel && !box.shape.length) ? scalar(a) : a;
                } finally {
                    this._scratch.forEach((q) => M._free(q));
                    M._nh5_reclaim(t.h, p, BigInt(n));
                }
            });
        }
        _ck2(rank) {
            return rank === -2 ? rank : this._ck(rank);
        }
        _numbers(p, n) {
            const v = this._view();
            return Array.from({ length: n }, (_, i) => Number(v.getBigUint64(p + 8 * i, true)));
        }

        /** a value of JavaScript in the library's memory: { h: its type, p, shape, n } */
        _encode(m, value, shape) {
            const a = arrayOf(value, shape), M = this.M, n = product(a.shape);
            let h, p;
            if (a.dtype === 'record' || a.dtype === 'list') {
                throw new NeoH5Error(a.dtype + 's can be read, but not written from JavaScript: copy() keeps them');
            }
            if (a.dtype === 'string') {
                const at = Uint32Array.from(a.data, (s) => m.str(s));
                p = m.put(new Uint8Array(at.buffer));
                h = PREDEFINED.string;
            } else {
                const d = a.data;
                p = m.put(ArrayBuffer.isView(d) ? new Uint8Array(d.buffer, d.byteOffset, d.byteLength) : Uint8Array.from(d));
                h = this._type(m, a.dtype);
            }
            return { h, p, shape: a.shape, n, dtype: a.dtype, M };
        }
        /** the type of a name such as 'float32' */
        _type(m, name, native) {
            const M = this.M;
            if (PREDEFINED[name]) return PREDEFINED[name];
            if (name === 'float16') return m.type(M._nh5_type_float(2));
            if (name === 'bool') {
                const h = m.type(M._nh5_type_enum(PREDEFINED.int8));
                this._ck(M._nh5_type_add_enum(h, m.str('FALSE'), m.put([0])));
                this._ck(M._nh5_type_add_enum(h, m.str('TRUE'), m.put([1])));
                return h;
            }
            const c = /^complex(64|128)$/.exec(name);
            if (c) {
                const part = PREDEFINED['float' + c[1] / 2], h = m.type(native ? M._nh5_type_complex(part) : M._nh5_type_record(c[1] / 8));
                if (!native) {
                    this._ck(M._nh5_type_add_field(h, m.str('r'), 0, part));
                    this._ck(M._nh5_type_add_field(h, m.str('i'), c[1] / 16, part));
                }
                return h;
            }
            const s = /^string(\d+)$/.exec(name);
            if (s) return m.type(M._nh5_type_string(Number(s[1]), 1));
            throw new NeoH5Error("there is no type '" + name + "'");
        }
    }

    const plain = (name) => String(name).replace(/^.*[/\\]/, '') || 'file';

    function bytesOf(s) {
        if (s instanceof Uint8Array) return s;
        if (ArrayBuffer.isView(s)) return new Uint8Array(s.buffer, s.byteOffset, s.byteLength);
        if (s instanceof ArrayBuffer || (typeof SharedArrayBuffer !== 'undefined' && s instanceof SharedArrayBuffer)) return new Uint8Array(s);
        throw new NeoH5Error('a file is opened from an ArrayBuffer or a Uint8Array (for a File, a Blob or a URL: openRemote)');
    }

    /** the single element of an array: a number, a BigInt when it is too large for one, text, true or false ... */
    function scalar(a) {
        if (a.dtype === 'record') {
            const o = {};
            for (const k in a.data) o[k] = a.data[k].shape.length ? a.data[k] : scalar(a.data[k]);
            return o;
        }
        if (/^complex/.test(a.dtype) || a.itemSize || a.shape.length) return a;
        const v = a.data[0];
        if (a.dtype === 'bool') return v !== 0;
        return typeof v === 'bigint' && BigInt(Number(v)) === v && Number.isSafeInteger(Number(v)) ? Number(v) : v;
    }

    /** a value to write as an NDArray */
    function arrayOf(v, shape) {
        if (v instanceof NDArray) return shape ? new NDArray(v.data, shape, v.dtype) : v;
        if (typeof v === 'number') v = new NDArray(Float64Array.of(v), [], 'float64');
        else if (typeof v === 'bigint') v = new NDArray(v > 0x7fffffffffffffffn ? BigUint64Array.of(v) : BigInt64Array.of(v), []);
        else if (typeof v === 'boolean') v = new NDArray(Uint8Array.of(v), [], 'bool');
        else if (typeof v === 'string') v = new NDArray([v], [], 'string');
        else if (ArrayBuffer.isView(v) && dtypeOf(v)) v = new NDArray(v);
        else if (Array.isArray(v)) v = nested(v);
        else if (v && typeof v === 'object' && v.data !== undefined) v = new NDArray(v.data, v.shape, v.dtype);
        else throw new NeoH5Error('this value cannot be stored: ' + Object.prototype.toString.call(v));
        return shape ? new NDArray(v.data, shape, v.dtype) : v;
    }

    /** nested lists of numbers, text, or true and false */
    function nested(v) {
        const shape = [], flat = v.flat(Infinity);
        for (let a = v; Array.isArray(a); a = a[0]) shape.push(a.length);
        const even = (a, d) => (d === shape.length ? !Array.isArray(a)
            : Array.isArray(a) && a.length === shape[d] && a.every((x) => even(x, d + 1)));
        if (!even(v, 0)) throw new NeoH5Error('the lists are not all of one length');
        const kind = flat.length ? typeof flat[0] : 'number';
        if (flat.some((x) => typeof x !== kind)) throw new NeoH5Error('a list with values of several kinds cannot be stored');
        if (kind === 'string') return new NDArray(flat, shape, 'string');
        if (kind === 'number') return new NDArray(Float64Array.from(flat), shape);
        if (kind === 'boolean') return new NDArray(Uint8Array.from(flat), shape, 'bool');
        if (kind === 'bigint') return new NDArray(BigInt64Array.from(flat), shape);
        throw new NeoH5Error('a list of this kind cannot be stored: ' + kind);
    }

    /** a selection, for each dimension null (all), an index, or [start, stop, step], as start, count and step */
    function region(sel, dims) {
        const r = { start: [], count: [], step: [], shape: [] };
        sel = sel === undefined || sel === null ? [] : Array.isArray(sel) ? sel : [sel];
        if (sel.length > dims.length) throw new NeoH5Error('the selection has ' + sel.length + ' dimensions, not ' + dims.length);
        dims.forEach((n, d) => {
            const s = sel[d];
            const whole = (v) => {
                if (!Number.isInteger(v)) throw new NeoH5Error('an index is a whole number, not ' + v);
                return v;
            };
            if (typeof s === 'number') {
                const i = whole(s) < 0 ? s + n : s;
                if (i < 0 || i >= n) throw new NeoH5Error('index ' + s + ' is outside dimension ' + d + ' of ' + n);
                r.start.push(i);
                r.count.push(1);
                r.step.push(1);
                return;
            }
            if (s !== undefined && s !== null && !Array.isArray(s)) throw new NeoH5Error('a selection is null, an index or [start, stop, step]');
            const end = (v, otherwise) => (v === undefined || v === null ? otherwise : Math.min(n, Math.max(0, whole(v) < 0 ? v + n : v)));
            const [b, e, k] = s || [], step = k === undefined || k === null ? 1 : whole(k);
            if (step < 1) throw new NeoH5Error('a step is positive');
            const lo = end(b, 0), count = Math.max(0, Math.ceil((end(e, n) - lo) / step));
            r.start.push(count ? lo : 0);
            r.count.push(count);
            r.step.push(step);
            r.shape.push(count);
        });
        return r;
    }

    // ---- what is in a file
    class Node {
        constructor(file, id, name) {
            this._file = file;
            this._id = id;
            this.name = name;
            this._h5 = file._h5;
        }
        get id() {
            if (!this._file._ids.has(this._id)) throw new NeoH5Error('the file, or this object, is closed');
            return this._id;
        }
        /** all attributes, as an object */
        get attrs() {
            const h5 = this._h5, M = h5.M, id = this.id, o = {};
            h5._with((m) => {
                const n = Number(h5._ck(M._nh5_nattrs(id))), b = m.size(65536);
                for (let i = 0; i < n; i++) {
                    h5._ck(M._nh5_attr_name(id, BigInt(i), b, 65536));
                    const k = h5._str(b);
                    Object.defineProperty(o, k, { value: this.attr(k), enumerable: true, configurable: true, writable: true });
                }
            });
            return o;
        }
        /** one attribute */
        attr(name) {
            const h5 = this._h5, id = this.id;
            return h5._with((m) => h5._read(m.type(h5.M._nh5_attr(id, m.str(name)))));
        }
        /** write an attribute; dtype: the type to store it as, such as 'int32' */
        setAttr(name, value, dtype) {
            const h5 = this._h5, M = h5.M, id = this.id;
            h5._with((m) => {
                if (dtype) value = converted(value, dtype);
                const a = h5._encode(m, value);
                h5._ck(M._nh5_attr_write(id, m.str(name), a.h, a.shape.length, m.u64(a.shape), a.p));
            });
            return this;
        }
        deleteAttr(name) {
            const id = this.id;
            this._h5._with((m) => this._h5._ck(this._h5.M._nh5_attr_delete(id, m.str(name))));
        }
        close() {
            this._file._drop(this._id);
        }
    }

    /** a number or an array of numbers in another type */
    function converted(v, dtype) {
        const a = arrayOf(v), A = ARRAYS[dtype];
        if (!A || !ArrayBuffer.isView(a.data)) throw new NeoH5Error('this value cannot be stored as ' + dtype);
        const big = A === BigInt64Array || A === BigUint64Array, was = typeof a.data[0] === 'bigint';
        return new NDArray(A.from(a.data, big === was ? undefined : big ? (x) => BigInt(x) : (x) => Number(x)), a.shape, dtype);
    }

    class Dataset extends Node {
        _dims(max) {
            const h5 = this._h5, id = this.id;
            return h5._with((m) => {
                const a = m.size(256), b = m.size(256), r = h5._ck2(h5.M._nh5_shape(id, a, b)), v = h5._view();
                if (r === -2) return null;
                return Array.from({ length: r }, (_, i) => v.getBigUint64((max ? b : a) + 8 * i, true)).map((x) => (x === UNLIMITED ? null : Number(x)));
            });
        }
        /** the length of each dimension; null for a dataset without data */
        get shape() {
            return this._dims(false);
        }
        /** how far each dimension can grow, null for without limit */
        get maxshape() {
            return this._dims(true);
        }
        /** the shape of a chunk, or null */
        get chunks() {
            const h5 = this._h5, id = this.id;
            return h5._with((m) => {
                const c = m.size(264);
                return h5._ck(h5.M._nh5_layout(id, c)) === 2 ? h5._numbers(c, this.shape.length) : null;
            });
        }
        /** the type of the elements as they are read, such as 'float64' */
        get dtype() {
            const h5 = this._h5, id = this.id;
            return h5._with((m) => h5._plan(m, m.type(h5.M._nh5_type_of(id))).dtype);
        }
        /** an enumeration's names and their values, or null */
        get names() {
            const h5 = this._h5, id = this.id;
            return h5._with((m) => h5._plan(m, m.type(h5.M._nh5_type_of(id))).names || null);
        }
        /** all values, or those of a selection: for each dimension null, an index, or [start, stop, step] */
        read(sel) {
            return this._h5._read(this.id, sel);
        }
        /** write all values, or those of a selection; one number fills it */
        write(value, sel) {
            const h5 = this._h5, M = h5.M, id = this.id;
            h5._with((m) => {
                const box = region(sel, this.shape || []), n = product(box.count);
                let a = arrayOf(value);
                if (product(a.shape) === 1 && n !== 1 && !/^complex/.test(a.dtype)) {
                    a = new NDArray(Array.isArray(a.data) ? new Array(n).fill(a.data[0]) : new a.data.constructor(n).fill(a.data[0]), [n], a.dtype);
                }
                if (product(a.shape) !== n) throw new NeoH5Error(product(a.shape) + ' values for ' + n + ' elements');
                const e = h5._encode(m, a);
                h5._ck(M._nh5_write(id, e.h, m.u64(box.start), m.u64(box.count), m.u64(box.step), e.p));
            });
        }
        resize(shape) {
            const id = this.id;
            if (shape.length !== this.shape.length) throw new NeoH5Error('the dataset has ' + this.shape.length + ' dimensions');
            this._h5._with((m) => this._h5._ck(this._h5.M._nh5_resize(id, m.u64(shape))));
        }
    }

    class Group extends Node {
        /** the names of the members */
        keys() {
            const h5 = this._h5, M = h5.M, id = this.id;
            return h5._with((m) => {
                const n = Number(h5._ck(M._nh5_nchildren(id))), b = m.size(65536), out = [];
                for (let i = 0; i < n; i++) {
                    h5._ck2(M._nh5_child(id, BigInt(i), b, 65536, 0));
                    out.push(h5._str(b));
                }
                return out;
            });
        }
        has(path) {
            const id = this.id;
            return this._h5._with((m) => this._h5.M._nh5_exists(id, m.str(path)) === 1);
        }
        /** a Group or a Dataset */
        get(path) {
            const h5 = this._h5, id = this.id;
            const h = h5._with((m) => h5._ck(h5.M._nh5_get(id, m.str(path))));
            return this._file._node(h, path[0] === '/' ? path : this.name.replace(/\/$/, '') + '/' + path);
        }
        /** make a group, and those on the way to it */
        group(path) {
            const h5 = this._h5, id = this.id;
            const h = h5._with((m) => h5._ck(h5.M._nh5_mkgroup(id, m.str(path))));
            return this._file._node(h, path[0] === '/' ? path : this.name.replace(/\/$/, '') + '/' + path);
        }
        /** make a dataset with these values, or with null and the options shape and dtype an empty one. More options:
         *  chunks, maxshape, compression ('gzip', 'lzf' or 0 to 9), shuffle, fletcher32, nbit, scaleoffset,
         *  fillvalue, nativeComplex */
        create(path, value, options) {
            const h5 = this._h5, M = h5.M, id = this.id, o = options || {};
            const h = h5._with((m) => {
                const a = value === null || value === undefined ? null : h5._encode(m, value, o.shape);
                if (!a && !o.shape) throw new NeoH5Error('a dataset needs values or a shape');
                const shape = a ? a.shape : Array.from(o.shape), r = shape.length, dtype = o.dtype || (a ? a.dtype : 'float64');
                const t = h5._type(m, dtype, o.nativeComplex);
                const c = o.compression, packs = c !== undefined && c !== null && c !== false;
                const level = c === 'lzf' || !packs ? -1 : c === 'gzip' || c === true ? 4 : c;
                if (level !== -1 && !(Number.isInteger(level) && level >= 0 && level <= 9)) throw new NeoH5Error("compression is 'gzip', 'lzf' or a level from 0 to 9");
                for (const k of ['chunks', 'maxshape']) {
                    if (o[k] && o[k].length !== r) throw new NeoH5Error(k + ' has ' + o[k].length + ' dimensions, the data ' + r);
                }
                const some = (k) => o[k] !== undefined && o[k] !== null && o[k] !== false;
                const chunked = packs || ['chunks', 'maxshape', 'shuffle', 'fletcher32', 'nbit', 'scaleoffset'].some(some);
                let fill = 0;
                if (some('fillvalue')) {
                    if (!ARRAYS[dtype] || dtype === 'bool') throw new NeoH5Error('fillvalue is for integers and floating-point numbers');
                    fill = h5._encode(m, converted(o.fillvalue, dtype)).p;
                }
                const scale = some('scaleoffset') ? 1 : 0;
                const p = m.put(new Uint8Array(Int32Array.of(chunked ? 2 : -1, m.u64(o.chunks), level, o.shuffle ? 1 : 0, o.fletcher32 ? 1 : 0, fill,
                    c === 'lzf' ? 1 : 0, o.nbit ? 1 : 0, scale, scale ? Number(o.scaleoffset) | 0 : 0).buffer));
                const d = h5._ck(M._nh5_create(id, m.str(path), t, r, m.u64(shape), m.u64(o.maxshape), p));
                if (a && a.n && M._nh5_write(d, a.h, 0, 0, 0, a.p) < 0) {
                    const e = new NeoH5Error(h5._str(M._nh5_errmsg()));
                    M._nh5_close(d);
                    throw e;
                }
                return d;
            });
            return this._file._node(h, path[0] === '/' ? path : this.name.replace(/\/$/, '') + '/' + path);
        }
        delete(path) {
            const id = this.id;
            this._h5._with((m) => this._h5._ck(this._h5.M._nh5_unlink(id, m.str(path))));
        }
        /** a second name for an object (target: a Dataset or Group), a link to a path, or, with file, to one in
         *  another file */
        link(path, target, file) {
            const h5 = this._h5, M = h5.M, id = this.id;
            h5._with((m) => h5._ck(target instanceof Node ? M._nh5_hardlink(id, m.str(path), target.id)
                : file ? M._nh5_extlink(id, m.str(path), m.str(file), m.str(target)) : M._nh5_softlink(id, m.str(path), m.str(target))));
        }
    }

    class File extends Group {
        constructor(h5, path, mode, temporary) {
            const id = h5._with((m) => h5._ck(h5.M._nh5_open(m.str(path), m.str(mode))));
            super({ _h5: h5, _ids: new Set([id]) }, id, '/');
            this._file = this;
            this._ids = new Set([id]);
            this._path = path;
            this._temporary = temporary;
        }
        _node(h, name) {
            const k = this._h5.M._nh5_kind(h), C = k === GROUP ? Group : k === DATASET ? Dataset : k === TYPE ? Node : null;
            this._ids.add(h);
            if (!C) {
                this._drop(h);
                throw new NeoH5Error("'" + name + "' is neither a group nor a dataset");
            }
            const o = new C(this, h, name);
            if (this._h5._gone) this._h5._gone.register(o, { file: this, id: h });
            return o;
        }
        _drop(id) {
            if (this._ids.delete(id)) this._h5.M._nh5_close(id);
        }
        /** write everything to the file */
        flush() {
            this._h5._ck(this._h5.M._nh5_flush(this.id));
        }
        /** the content of the file (flushed first) */
        bytes() {
            if (this._ids.has(this._id)) this.flush();
            else throw new NeoH5Error('the file is closed: call bytes() before close()');
            return this._h5.M.FS.readFile(this._path);
        }
        /** close the file and every object from it. A file in memory is gone then: take its bytes() first */
        close() {
            if (!this._ids.has(this._id)) return;
            const M = this._h5.M, FS = M.FS;
            for (const id of this._ids) if (id !== this._id) M._nh5_close(id);
            const r = M._nh5_close(this._id), e = r < 0 ? this._h5._str(M._nh5_errmsg()) : '';
            this._ids.clear();
            if (this._temporary) {
                FS.unlink(this._path);
                FS.rmdir(this._path.replace(/\/[^/]*$/, ''));
            }
            if (e) throw new NeoH5Error(e);
        }
    }

    // ---- files read in parts
    /** { size, read(offset, length) } for a URL, a File or a Blob; first: bytes that came along */
    async function remoteSource(s, o) {
        if (typeof s === 'string' || (typeof URL !== 'undefined' && s instanceof URL)) {
            const url = String(s), page = o.pageSize || 65536;
            let tag;
            const get = async (from, to) => {
                const init = Object.assign({}, o.fetch), headers = new Headers(init.headers);
                headers.set('Range', 'bytes=' + from + '-' + (to - 1));
                const r = await fetch(url, Object.assign(init, { headers }));
                if (!r.ok) throw new NeoH5Error(url + ': HTTP status ' + r.status);
                return r;
            };
            const r = await get(0, page), range = /\/(\d+)\s*$/.exec(r.headers.get('Content-Range') || ''), first = new Uint8Array(await r.arrayBuffer());
            if (r.status !== 206) return { size: first.length, first, read: async (a, n) => first.subarray(a, a + n) };
            if (!range) {       // a server of another origin that does not expose the size
                const all = new Uint8Array(await (await fetch(url, o.fetch)).arrayBuffer());
                return { size: all.length, first: all, read: async (a, n) => all.subarray(a, a + n) };
            }
            tag = r.headers.get('ETag') || r.headers.get('Last-Modified');
            return {
                size: Number(range[1]), first,
                read: async (a, n) => {
                    const q = await get(a, a + n), t = q.headers.get('ETag') || q.headers.get('Last-Modified');
                    if (q.status !== 206 || t !== tag) throw new NeoH5Error(url + ' changed while it was read');
                    return new Uint8Array(await q.arrayBuffer());
                }
            };
        }
        if (typeof Blob !== 'undefined' && s instanceof Blob) {
            return { size: s.size, read: async (a, n) => new Uint8Array(await s.slice(a, a + n).arrayBuffer()) };
        }
        if (s && typeof s.read === 'function' && s.size !== undefined) return s;
        throw new NeoH5Error('openRemote takes a URL, a File, a Blob, or an object with size and read(offset, length)');
    }

    /**
     * The library reads a file through ordinary calls, which cannot wait. So each step runs with the parts of the file
     * that are here; where one is missing, the step fails, the part is fetched, and the step runs again.
     */
    class RemoteFile {
        constructor(h5, source, o) {
            this._h5 = h5;
            this._source = source;
            this._size = Number(source.size);
            this._page = o.pageSize || 65536;
            this._limit = o.cacheBytes || 256 << 20;
            this._pages = new Map();
            this._missing = new Set();
            this._last = -1;
            this._ahead = 1;
            this._busy = Promise.resolve();
            /** what was fetched so far */
            this.stats = { requests: 0, bytes: 0 };
            if (source.first) this._keep(0, source.first);
        }
        _keep(first, b) {
            const n = this._page;
            for (let i = 0; i * n < b.length; i++) {
                if ((i + 1) * n <= b.length || (first + i) * n + b.length - i * n >= this._size) this._pages.set(first + i, b.subarray(i * n, (i + 1) * n));
            }
        }
        /** the file system's read: copies what is here, and notes what is not */
        _pull(out, at, length, position) {
            const n = this._page, end = Math.min(this._size, position + length);
            if (position >= end) return 0;
            let all = true;
            for (let k = Math.floor(position / n); k * n < end; k++) {
                this._used.add(k);
                if (!this._pages.has(k)) {
                    this._missing.add(k);
                    all = false;
                }
            }
            if (!all) throw new this._h5.M.FS.ErrnoError(29);       // EIO
            for (let k = Math.floor(position / n); k * n < end; k++) {
                const lo = Math.max(position, k * n), hi = Math.min(end, (k + 1) * n);
                out.set(this._pages.get(k).subarray(lo - k * n, hi - k * n), at + lo - position);
            }
            return end - position;
        }
        async _fetch() {
            const want = Array.from(this._missing).sort((a, b) => a - b), last = Math.ceil(this._size / this._page);
            this._missing.clear();
            // a step that misses something again and again reads ahead, each time further: up to 8 MB where one
            // miss follows the last, 1 MB elsewhere
            const most = (want[0] === this._last ? 8 : 1) * 1048576 / this._page;
            this._ahead = ++this._tries < 3 && want[0] !== this._last ? 1 : Math.max(1, Math.min(most, this._ahead * 2));
            for (let k = 1, e = want[want.length - 1]; k < this._ahead && e + k < last; k++) if (!this._pages.has(e + k)) want.push(e + k);
            this._last = want[want.length - 1] + 1;
            const runs = [];
            for (const k of want) {
                const r = runs[runs.length - 1];
                if (r && k - r[1] <= 1) r[1] = k + 1;
                else runs.push([k, k + 1]);
            }
            for (let i = 0; i < runs.length; i += 6) {
                await Promise.all(runs.slice(i, i + 6).map(async ([a, b]) => {
                    const at = a * this._page, n = Math.min(this._size, b * this._page) - at;
                    const got = await this._source.read(at, n), u = got instanceof Uint8Array ? got : new Uint8Array(got);
                    if (u.length !== n) throw new NeoH5Error(u.length + ' bytes came for ' + n + ' at ' + at);
                    this.stats.requests++;
                    this.stats.bytes += n;
                    this._keep(a, u);
                }));
            }
        }
        /** run a step until nothing is missing. undo: gives back what a step returned that missed something unseen */
        _run(step, undo) {
            const go = async () => {
                this._used = new Set();
                this._last = -1;
                this._tries = 0;
                this._ahead = 1;
                for (;;) {
                    let r, error = null;
                    this._missing.clear();
                    try {
                        r = step();
                    } catch (e) {
                        error = e;
                    }
                    if (!this._missing.size) {
                        // the pages of this step come last in the map; the oldest go
                        for (const k of this._used) {
                            const p = this._pages.get(k);
                            this._pages.delete(k);
                            this._pages.set(k, p);
                        }
                        for (const k of this._pages.keys()) {
                            if (this._pages.size * this._page <= this._limit) break;
                            this._pages.delete(k);
                        }
                        if (error) throw error;
                        return r;
                    }
                    if (!error && undo) undo(r);
                    await this._fetch();
                }
            };
            const p = this._busy.then(go);
            this._busy = p.catch(() => undefined);
            return p;
        }
        async _open() {
            const h5 = this._h5, FS = h5.M.FS, path = h5._place('file', true), dir = path.replace(/\/[^/]*$/, '');
            FS.writeFile(path, new Uint8Array(0));
            const node = FS.lookupPath(path).node, self = this;
            Object.defineProperty(node, 'usedBytes', { get: () => self._size });
            node.stream_ops = Object.assign({}, node.stream_ops, {
                read: (stream, buffer, offset, length, position) => self._pull(buffer, offset, length, position)
            });
            this._dir = dir;
            try {
                this._f = await this._run(() => new File(h5, path, 'r', true), (f) => {
                    f._temporary = false;
                    f.close();
                });
            } catch (e) {
                FS.unlink(path);
                FS.rmdir(dir);
                throw e;
            }
            this.name = '/';
            this._root = new RemoteGroup(this, this._f);
        }
        /** a group or a dataset. Its methods give Promises */
        get(path) {
            return this._root.get(path);
        }
        keys() {
            return this._root.keys();
        }
        has(path) {
            return this._root.has(path);
        }
        attrs() {
            return this._root.attrs();
        }
        /** close the file, after what was begun */
        close() {
            return this._run(() => this._f.close());
        }
    }

    class RemoteNode {
        constructor(file, node) {
            this._file = file;
            this._node = node;
            this.name = node.name;
        }
        attrs() {
            return this._file._run(() => this._node.attrs);
        }
    }

    class RemoteGroup extends RemoteNode {
        keys() {
            return this._file._run(() => this._node.keys());
        }
        has(path) {
            return this._file._run(() => this._node.has(path));
        }
        get(path) {
            const f = this._file;
            return f._run(() => {
                const n = this._node.get(path);
                if (!(n instanceof Dataset)) return n instanceof Group ? new RemoteGroup(f, n) : new RemoteNode(f, n);
                const d = new RemoteDataset(f, n);
                for (const k of ['shape', 'maxshape', 'chunks', 'dtype']) d[k] = n[k];
                return d;
            }, (r) => r._node.close());
        }
    }

    class RemoteDataset extends RemoteNode {
        /** all values or a part, as Dataset.read */
        read(sel) {
            const f = this._file, n = this._node;
            return f._run(() => {
                this._foresee(region(sel, this.shape || []));
                return f._missing.size ? undefined : n.read(sel);
            });
        }
        /** note the parts of the file that hold a region, so they come in one go and not one after the other */
        _foresee(box) {
            const f = this._file, h5 = f._h5, M = h5.M, id = this._node.id, page = f._page, r = box.count.length;
            const need = (at, n) => {
                for (let k = Math.floor(at / page), e = Math.min(f._size, at + n); k * page < e; k++) {
                    f._used.add(k);
                    if (!f._pages.has(k)) f._missing.add(k);
                }
            };
            if (!product(box.count) || !r) return;
            if (!this.chunks) {
                const at = M._neoh5_H5Dget_offset(id), total = Number(M._nh5_storage_size(id)), size = total / product(this.shape);
                if (at < 0n || at === UNLIMITED || !(size > 0) || !Number.isInteger(size)) return;
                // the rows of the box, while they are few: from its first element to its last in the inner dimensions
                let d = 0, rows = 1;
                while (d < r - 1 && rows * box.count[d] <= 4096) rows *= box.count[d++];
                const step = new Array(r).fill(1);
                for (let i = r - 2; i >= 0; i--) step[i] = step[i + 1] * this.shape[i + 1];
                let lo = 0, hi = 0;
                for (let i = d; i < r; i++) {
                    lo += box.start[i] * step[i];
                    hi += (box.start[i] + (box.count[i] - 1) * box.step[i]) * step[i];
                }
                each(box.count.slice(0, d), (k) => {
                    const o = k.reduce((s, x, i) => s + (box.start[i] + x * box.step[i]) * step[i], 0);
                    need(Number(at) + (o + lo) * size, (hi - lo + 1) * size);
                });
                return;
            }
            const c = this.chunks, first = [], count = [];
            for (let i = 0; i < r; i++) {
                first.push(Math.floor(box.start[i] / c[i]));
                count.push(Math.floor((box.start[i] + (box.count[i] - 1) * box.step[i]) / c[i]) - first[i] + 1);
            }
            if (product(count) > 100000) return;
            h5._with((m) => {
                const o = m.size(8 * r), mask = m.size(4), at = m.size(8), n = m.size(8);
                let known = true;               // false: the index itself has to come first
                each(count, (k) => {
                    if (!known) return;
                    const v = h5._view();
                    k.forEach((x, i) => v.setBigUint64(o + 8 * i, BigInt((first[i] + x) * c[i]), true));
                    if (M._neoh5_H5Dget_chunk_info_by_coord(id, o, mask, at, n) < 0) {
                        known = false;
                        return;
                    }
                    const w = h5._view(), a = w.getBigUint64(at, true);
                    if (a !== UNLIMITED) need(Number(a), Number(w.getBigUint64(n, true)));
                });
            });
        }
    }

    /** f(index) for every index of a box */
    function each(count, f) {
        const k = count.map(() => 0);
        for (;;) {
            f(k);
            let d = k.length - 1;
            while (d >= 0 && ++k[d] === count[d]) k[d--] = 0;
            if (d < 0) return;
        }
    }

    return { init, NDArray, NeoH5Error };
});
