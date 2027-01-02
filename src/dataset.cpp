/*
 * NeoH5 - datasets: layouts, chunk indices, filters and the I/O engine
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "nh5.hpp"
#include "jdata.hpp"
#include <algorithm>
#include <atomic>
#include <thread>
#ifdef NEOH5_EXTERNAL_DEFLATE
// the host program supplies the zlib-stream codec, and src/jdai is not compiled in
extern "C" int neoh5_inflate_hook(const unsigned char* in, size_t n, size_t expect, unsigned char** out, size_t* outn);
extern "C" int neoh5_deflate_hook(const unsigned char* in, size_t n, int level, int nthread, unsigned char** out,
                                  size_t* outn);
#else
#include "jdai/codec.hpp"
#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__)
    #include "jdai/threads.hpp"
    #define NEOH5_KEPT_THREADS
#endif
#endif

namespace nh5 {

int g_nthreads = 0;
static std::atomic<int> g_inner_threads(1);   // threads available inside one job of pfor

int nthreads() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    return 1;                       // WebAssembly without threads: none can start
#endif
    if (g_nthreads > 0) {
        return g_nthreads;
    }
    static const unsigned n = std::thread::hardware_concurrency();      // a system call
    return n ? (int)std::min(n, 16u) : 4;
}

void pfor(size_t n, int nth, const std::function<void(size_t)>& fn) {
    const int workers = (int)std::min<size_t>(n ? n : 1, (size_t)std::max(nth, 1));
    g_inner_threads = std::max(1, nthreads() / workers);
#ifndef NEOH5_EXTERNAL_DEFLATE
    jdai::set_threads(g_inner_threads);
#endif
    if (n <= 1 || nth <= 1) {
        for (size_t i = 0; i < n; i++) {
            fn(i);
        }
        return;
    }
    std::atomic<size_t> next(0);
    std::string err;
    std::mutex em;
    auto work = [&]() {
        for (;;) {
            size_t i = next++;
            if (i >= n) {
                break;
            }
            try {
                fn(i);
            } catch (std::exception& e) {
                std::lock_guard<std::mutex> lk(em);
                if (err.empty()) {
                    err = e.what();
                }
                next = n;
            }
        }
    };
#ifdef NEOH5_KEPT_THREADS
    // a browser's page cannot start a thread and wait for it in one call: jdai keeps the ones it has
    jdai::fork_join(std::min<size_t>(n, (size_t)nth), [&](size_t) {
        work();
    });
#else
    std::vector<std::thread> th;
    for (int k = 1; k < nth && memsz(k) < n; k++) {
        th.push_back(std::thread(work));
    }
    work();
    for (size_t k = 0; k < th.size(); k++) {
        th[k].join();
    }
#endif
    if (!err.empty()) {
        throw Error(err);
    }
}

/* ---------------------------------------------------------------- filters */
static std::vector<FilterDef>& registry() {
    static std::vector<FilterDef> r;
    return r;
}
void registerFilter(u16 id, const char* name, FilterFn fn) {
    std::vector<FilterDef>& r = registry();
    for (size_t i = 0; i < r.size(); i++)
        if (r[i].id == id) {
            r[i].fn = fn;
            return;
        }
    FilterDef d = {id, name ? name : "", fn};
    r.push_back(d);
}
static FilterFn userFilter(u16 id) {
    std::vector<FilterDef>& r = registry();
    for (size_t i = 0; i < r.size(); i++)
        if (r[i].id == id) {
            return r[i].fn;
        }
    return nullptr;
}
bool filterAvail(u16 id) {
    return id == 1 || id == 2 || id == 3 || builtinFilter(id) || userFilter(id) != nullptr;
}
#ifdef NEOH5_EXTERNAL_DEFLATE
static bool inflateTo(const Bytes& in, Bytes& out, size_t expect, size_t) {
    unsigned char* ob = nullptr;
    size_t n = 0;
    if (neoh5_inflate_hook(in.data(), in.size(), expect ? expect : in.size() * 4, &ob, &n) || (!ob && n)) {
        free(ob);
        fail("deflate stream corrupt");
    }
    out.assign(ob, ob + n);
    free(ob);
    return false;
}

static bool deflateFrom(const Bytes& in, Bytes& out, int level, int nth) {
    unsigned char* ob = nullptr;
    size_t n = 0;
    if (neoh5_deflate_hook(in.data(), in.size(), level, nth, &ob, &n) || !ob) {
        free(ob);
        return false;
    }
    out.assign(ob, ob + n);
    free(ob);
    return true;
}

static void shuffle(const u8* s, u8* d, size_t n, size_t es) {
    for (size_t b = 0; b < es; b++) {
        for (size_t k = 0; k < n; k++) {
            d[b * n + k] = s[k * es + b];
        }
    }
}

static void unshuffle(const u8* s, u8* d, size_t n, size_t es) {
    for (size_t b = 0; b < es; b++) {
        for (size_t k = 0; k < n; k++) {
            d[k * es + b] = s[b * n + k];
        }
    }
}
#else
/* Inflate into out. expect is the size if it is known, else 0. With shuffle > 1 (and a known
 * size) the bytes of elements of that size are put back in order on the way; returns whether
 * they were. */
static bool inflateTo(const Bytes& in, Bytes& out, size_t expect, size_t shuffle) {
    if (expect) {
        try {
            out.resize(expect);
            if (jdai::codec::zlib_decompress_into(in.data(), in.size(), out.data(), expect, shuffle)) {
                return shuffle > 1;
            }
        } catch (jdai::codec::BadData&) {
            // damaged, or longer than expected
        }
    }
    try {
        out = jdai::codec::zlib_decompress(in.data(), in.size());
    } catch (jdai::codec::BadData& e) {
        fail("deflate stream corrupt (%s)", e.what());
    }
    return false;
}

static bool deflateFrom(const Bytes& in, Bytes& out, int level, int nth) {
    jdai::codec::ParallelOptions o;
    o.level = std::max(0, std::min(level, 9));
    o.nthread = nth;
    out = jdai::codec::zlib_compress(in.data(), in.size(), o);
    return true;
}

static void shuffle(const u8* s, u8* d, size_t n, size_t es) {
    jdai::codec::shuffle_bytes(s, d, n, es);
}

static void unshuffle(const u8* s, u8* d, size_t n, size_t es) {
    jdai::codec::unshuffle_bytes(s, d, n, es);
}
#endif

/* the name stored with the filter, or the usual one of the filters HDF5 defines */
static const char* filterName(const Filter& f) {
    static const char* const known[] = {"none", "deflate", "shuffle", "fletcher32", "szip", "nbit", "scaleoffset"};
    return !f.name.empty() ? f.name.c_str() : (f.id < 7 ? known[f.id] : "unnamed");
}

void unfilter(const std::vector<Filter>& fl, u32 mask, Bytes& buf, size_t expect) {
    for (int i = (int)fl.size() - 1; i >= 0; i--) {
        if (mask & (1u << i)) {
            continue;
        }
        const Filter& f = fl[i];
        switch (f.id) {
            case 1: {
                // a shuffle keeps the size, and is undone together with the inflating
                const bool shuffled = i == 1 && fl[0].id == 2;
                const size_t es = shuffled && !(mask & 1) && !fl[0].cd.empty() ? fl[0].cd[0] : 0;
                Bytes o;
                if (inflateTo(buf, o, i == 0 || shuffled ? expect : 0, es > 1 && expect % es == 0 ? es : 0)) {
                    i--;
                }
                buf.swap(o);
                break;
            }
            case 2: {
                size_t es = f.cd.empty() ? 1 : f.cd[0];
                if (es <= 1 || buf.size() < es) {
                    break;
                }
                size_t n = buf.size() / es;
                Bytes o(buf.size());
                unshuffle(buf.data(), o.data(), n, es);
                memcpy(o.data() + n * es, buf.data() + n * es, buf.size() - n * es);
                buf.swap(o);
                break;
            }
            case 3: {
                if (buf.size() < 4) {
                    fail("fletcher32: chunk too small");
                }
                size_t n = buf.size() - 4;
                u32 stored = (u32)getle(&buf[n], 4);
                u32 c = fletcher32(buf.data(), n);
                u32 rev = ((c & 0xff) << 24) | ((c & 0xff00) << 8) | ((c >> 8) & 0xff00) | (c >> 24);
                if (stored != c && stored != rev) {
                    fail("fletcher32 checksum mismatch");
                }
                buf.resize(n);
                break;
            }
            default: {
                FilterFn fn = userFilter(f.id);
                /* "optional" lets a writer leave the filter out, and it records that in the chunk's
                   mask: a chunk that went through the filter can't be read without it */
                if (!fn && builtinFilter(f.id)) {
                    decodeBuiltin(f, buf, i == 0 ? expect : 0);
                    break;
                }
                if (!fn) {
                    fail("filter %u (%s) is not available", f.id, filterName(f));
                }
                size_t bs = buf.size();
                void* p = malloc(bs ? bs : 1);
                memcpy(p, buf.data(), bs);
                std::vector<unsigned> cd(f.cd.begin(), f.cd.end());
                size_t n = fn(0x0100, cd.size(), cd.data(), bs, &bs, &p);
                if (!n) {
                    free(p);
                    fail("filter %u failed to decode", f.id);
                }
                buf.assign((u8*)p, (u8*)p + n);
                free(p);
            }
        }
    }
    if (expect && buf.size() != expect) {
        if (buf.size() < expect) {
            fail("decoded chunk is %zu bytes, expected %zu", buf.size(), expect);
        }
        buf.resize(expect);
    }
}

void applyFilters(const std::vector<Filter>& fl, Bytes& buf, u32& mask, size_t esize) {
    mask = 0;
    for (size_t i = 0; i < fl.size(); i++) {
        const Filter& f = fl[i];
        bool ok = true;
        switch (f.id) {
            case 1: {
                Bytes o;
                ok = deflateFrom(buf, o, f.cd.empty() ? 6 : (int)f.cd[0], g_inner_threads);
                if (ok) {
                    buf.swap(o);
                }
                break;
            }
            case 2: {
                size_t es = f.cd.empty() ? esize : f.cd[0];
                if (es <= 1 || buf.size() < es) {
                    break;
                }
                size_t n = buf.size() / es;
                Bytes o(buf.size());
                shuffle(buf.data(), o.data(), n, es);
                memcpy(o.data() + n * es, buf.data() + n * es, buf.size() - n * es);
                buf.swap(o);
                break;
            }
            case 3: {
                u32 c = fletcher32(buf.data(), buf.size());
                size_t n = buf.size();
                buf.resize(n + 4);
                putle(&buf[n], c, 4);
                break;
            }
            default: {
                FilterFn fn = userFilter(f.id);
                if (!fn) {
                    ok = builtinFilter(f.id) && encodeBuiltin(f, buf);
                    break;
                }
                size_t bs = buf.size();
                void* p = malloc(bs ? bs : 1);
                memcpy(p, buf.data(), bs);
                std::vector<unsigned> cd(f.cd.begin(), f.cd.end());
                size_t n = fn(0, cd.size(), cd.data(), bs, &bs, &p);
                if (n) {
                    buf.assign((u8*)p, (u8*)p + n);
                } else {
                    ok = false;
                }
                free(p);
            }
        }
        if (!ok) {
            if (f.flags & 1) {
                mask |= 1u << i;
            } else {
                fail("filter %u failed to encode", f.id);
            }
        }
    }
}

static std::vector<Filter> decodeFilters(const Bytes& raw) {
    Rd r(raw.data(), raw.size());
    std::vector<Filter> v;
    int ver = r.u1();
    int n = r.u1();
    if (ver == 1) {
        r.skip(6);
    }
    for (int i = 0; i < n; i++) {
        Filter f;
        f.id = r.u2();
        u16 nl = (ver == 1 || f.id >= 256) ? r.u2() : 0;
        f.flags = r.u2();
        u16 nc = r.u2();
        if (nl) {
            std::string s = r.str(ver == 1 ? (nl + 7) / 8 * 8 : nl);
            f.name = std::string(s.c_str());
        }
        for (u16 k = 0; k < nc; k++) {
            f.cd.push_back(r.u4());
        }
        if (ver == 1 && (nc & 1)) {
            r.skip(4);
        }
        v.push_back(f);
    }
    return v;
}
static Bytes encodeFilters(const std::vector<Filter>& v) {
    Wr w;
    w.u1(2);
    w.u1(v.size());
    for (size_t i = 0; i < v.size(); i++) {
        const Filter& f = v[i];
        w.u2(f.id);
        if (f.id >= 256) {
            w.u2(f.name.empty() ? 0 : f.name.size() + 1);
        }
        w.u2(f.flags);
        w.u2(f.cd.size());
        if (f.id >= 256 && !f.name.empty()) {
            w.raw(f.name);
            w.u1(0);
        }
        for (size_t k = 0; k < f.cd.size(); k++) {
            w.u4(f.cd[k]);
        }
    }
    return w.b;
}

/* ---------------------------------------------------------------- messages */
static void decodeLayout(const Bytes& raw, File* f, Store& s, const Shape& sp) {
    Rd r = f->rd(raw.data(), raw.size());
    s.ver = r.u1();
    if (s.ver < 3) {
        int nd = r.u1();
        s.cls = r.u1();
        r.skip(5);
        if (s.cls != 0) {
            s.addr = r.addr();
        }
        std::vector<u64> d;
        for (int i = 0; i < nd; i++) {
            d.push_back(r.u4());
        }
        if (s.cls == 2) {
            s.esize = (u32)d.back();
            s.cdims.assign(d.begin(), d.end() - 1);
        } else if (s.cls == 0) {
            u32 n = r.u4();
            r.need(n);
            s.inl.assign(r.p, r.p + n);
        }
        return;
    }
    s.cls = r.u1();
    if (s.cls == 0) {
        u16 n = r.u2();
        r.need(n);
        s.inl.assign(r.p, r.p + n);
    } else if (s.cls == 1) {
        s.addr = r.addr();
        s.size = r.len();
    } else if (s.cls == 2) {
        if (s.ver == 3) {
            int nd = r.u1();
            s.addr = r.addr();
            for (int i = 0; i < nd - 1; i++) {
                s.cdims.push_back(r.u4());
            }
            s.esize = r.u4();
            s.idx = 0;
        } else {
            s.lflags = r.u1();
            int nd = r.u1();
            int enc = r.u1();
            for (int i = 0; i < nd - 1; i++) {
                s.cdims.push_back(r.u(enc));
            }
            s.esize = (u32)r.u(enc);
            s.idx = r.u1();
            switch (s.idx) {
                case 1:
                    if (s.lflags & 2) {
                        s.sfsize = r.len();
                        s.smask = r.u4();
                    }
                    break;
                case 2:
                    break;
                case 3:
                    s.iparam[0] = r.u1();
                    break;
                case 4:
                    for (int i = 0; i < 5; i++) {
                        s.iparam[i] = r.u1();
                    }
                    break;
                case 5:
                    s.bt2node = r.u4();
                    s.iparam[0] = r.u1();
                    s.iparam[1] = r.u1();
                    break;
                default:
                    fail("unknown chunk index type %d", s.idx);
            }
            s.addr = r.addr();
        }
    } else if (s.cls == 3) {
        s.addr = r.addr();
        s.vidx = r.u4();
    } else {
        fail("unknown layout class %d", s.cls);
    }
    (void)sp;
}

static Bytes encodeLayout(const Store& s) {
    Wr w;
    w.u1(s.cls == 3 ? 4 : 3);
    w.u1(s.cls);
    if (s.cls == 3) {
        w.addr(s.addr);
        w.u4(s.vidx);
    } else if (s.cls == 0) {
        w.u2(s.inl.size());
        w.raw(s.inl.data(), s.inl.size());
    } else if (s.cls == 1) {
        w.addr(s.addr);
        w.len(s.size);
    } else {
        w.u1(s.cdims.size() + 1);
        w.addr(s.addr);
        for (size_t i = 0; i < s.cdims.size(); i++) {
            w.u4(s.cdims[i]);
        }
        w.u4(s.esize);
    }
    return w.b;
}

static Bytes encodeFill(int alloct, int fillt, bool defined, const Bytes& v, bool undefined) {
    Wr w;
    w.u1(3);
    w.u1((alloct & 3) | ((fillt & 3) << 2) | (defined ? 0x20 : 0) | (undefined ? 0x10 : 0));
    if (defined) {
        w.u4(v.size());
        w.raw(v.data(), v.size());
    }
    return w.b;
}

Dataset::Dataset(const NodeP& n) : node(n) {
    load();
}

void Dataset::load() {
    if (node->jd) {
        jdLoad(*this);
        return;
    }
    File* f = node->f;
    Msg* m = node->find(M_SPACE);
    if (!m) {
        fail("dataset has no dataspace");
    }
    space = decodeShape(m->data, f->sl);
    m = node->find(M_DTYPE);
    if (!m) {
        fail("dataset has no datatype");
    }
    ftype = decodeTypeMsg(m->data, m->flags, f);
    if ((m = node->find(M_FILL))) {
        Rd r = f->rd(m->data.data(), m->data.size());
        int v = r.u1();
        if (v < 3) {
            alloct = r.u1();
            fillt = r.u1();
            int def = r.u1();
            if (v == 1 || def) {
                if (r.left() >= 4) {
                    u32 n = r.u4();
                    r.need(n);
                    fill.assign(r.p, r.p + n);
                }
            }
            fillset = def != 0 && !fill.empty();
            fillundef = def == 0;
        } else {
            u8 fl = r.u1();
            alloct = fl & 3;
            fillt = (fl >> 2) & 3;
            if (fl & 0x20) {
                u32 n = r.u4();
                r.need(n);
                fill.assign(r.p, r.p + n);
                fillset = true;
            }
            fillundef = (fl & 0x10) != 0;
        }
    } else if ((m = node->find(M_FILLOLD))) {
        Rd r = f->rd(m->data.data(), m->data.size());
        u32 n = r.u4();
        r.need(n);
        fill.assign(r.p, r.p + n);
        fillset = n > 0;
    }
    if (!fill.empty() && fill.size() != ftype->size) {
        fill.clear();
    }
    bool allzero = true;
    for (size_t i = 0; i < fill.size(); i++) {
        allzero &= fill[i] == 0;
    }
    if (allzero) {
        fill.clear();
    }
    m = node->find(M_LAYOUT);
    decodeLayout(m->data, f, st, space);
    if (st.cls == 1 && st.ver < 3) {
        st.size = space.npoints() * ftype->size;
    }
    if (st.cls == 2 && std::count(st.cdims.begin(), st.cdims.end(), 0)) {
        fail("a chunk has a size of zero");
    }
    if (st.cls == 2 && (st.cdims.size() != space.dims.size() || st.cdims.empty())) {
        fail("chunk rank mismatch");
    }
    if ((m = node->find(M_FILTER))) {
        filters = decodeFilters(m->data);
    }
    if (node->find(M_EFL)) {
        extfile = "external";
    }
    if (st.cls == 3) {
        loadVirtual();
    }
}

u64 Dataset::chunkBytes() const {
    /* HDF5 chunks hold at most 4 GiB; a larger product comes from a corrupt layout */
    const u64 lim = 0xFFFFFFFFull;
    u64 n = ftype->size;
    for (size_t i = 0; i < st.cdims.size(); i++) {
        if (st.cdims[i] && n > lim / st.cdims[i]) {
            fail("chunk is larger than 4 GiB");
        }
        n *= st.cdims[i];
    }
    return n;
}

u32 Dataset::chunkMask(const std::vector<u64>& sc, const Chunk& c) const {
    if (st.lflags & 1)
        for (size_t d = 0; d < sc.size(); d++)
            if ((sc[d] + 1) * st.cdims[d] > space.dims[d]) {
                return ~0u;
            }
    return c.mask;
}

void Dataset::filterEdges() {
    if (!(st.lflags & 1)) {
        return;
    }
    for (auto it = chunks.begin(); it != chunks.end(); ++it) {
        u32 m = chunkMask(it->first, it->second);
        if (m != it->second.mask) {
            it->second.mask = m;
            it->second.size = chunkBytes();
        }
    }
    st.lflags &= ~1;
    idirty = true;
}

/* ---------------------------------------------------------------- chunk indices */
static void scaledFromIndex(u64 idx, const std::vector<u64>& grid, std::vector<u64>& sc) {
    int r = (int)grid.size();
    sc.assign(r, 0);
    for (int d = r - 1; d >= 0; d--) {
        sc[d] = idx % grid[d];
        idx /= grid[d];
    }
}

static void btree1Walk(File* f, u64 a, int rank, std::map<std::vector<u64>, Chunk>& out, const std::vector<u64>& cd,
                       std::vector<u64>& nodes, int depth = 0) {
    if (a == UNDEF || depth > 64) {
        return;
    }
    Bytes t;
    const u8* p = f->view(a, 8 + 2 * f->so, t);
    if (memcmp(p, "TREE", 4) || p[4] != 1) {
        fail("bad chunk B-tree node");
    }
    int lvl = p[5];
    u16 n = (u16)getle(p + 6, 2);
    size_t ks = 8 + 8 * (rank + 1);
    size_t sz = 8 + 2 * f->so + n * (ks + f->so) + ks;
    Bytes t2;
    const u8* q = f->view(a, sz, t2);
    nodes.push_back(a);
    Rd r = f->rd(q + 8 + 2 * f->so, sz - 8 - 2 * f->so);
    for (u16 i = 0; i < n; i++) {
        Chunk c;
        c.size = r.u4();
        c.mask = r.u4();
        std::vector<u64> sc(rank);
        for (int d = 0; d < rank; d++) {
            sc[d] = r.u8_() / cd[d];
        }
        r.u8_();
        c.addr = r.addr();
        if (lvl == 0) {
            out[sc] = c;
        } else {
            btree1Walk(f, c.addr, rank, out, cd, nodes, depth + 1);
        }
    }
}

static void readElems(File* f, const u8* p, size_t n, size_t esz, bool filt, u64 base, const std::function<void(u64, const Chunk&)>& cb) {
    for (size_t i = 0; i < n; i++) {
        const u8* e = p + i * esz;
        Chunk c;
        c.addr = getle(e, f->so);
        if (f->so < 8 && c.addr == (UNDEF >> (64 - 8 * f->so))) {
            c.addr = UNDEF;
        }
        if (filt) {
            size_t ls = esz - f->so - 4;
            c.size = getle(e + f->so, (int)ls);
            c.mask = (u32)getle(e + f->so + ls, 4);
        }
        if (c.addr != UNDEF) {
            cb(base + i, c);
        }
    }
}

void Dataset::loadChunks() {
    std::lock_guard<std::mutex> lk(mtx);
    if (loaded) {
        return;
    }
    try {
        readIndex();
    } catch (...) {                 // a part of the index would pass for all of it the next time
        chunks.clear();
        treenodes.clear();
        throw;
    }
    loaded = true;
}
void Dataset::readIndex() {
    if (node->jd) {
        if (node->jd->places) {
            node->jd->places(chunks);
        }
        return;
    }
    File* f = node->f;
    int r = space.rank();
    u64 cb = chunkBytes();
    std::vector<u64> maxg(r), curg(r);
    for (int d = 0; d < r; d++) {
        curg[d] = (space.dims[d] + st.cdims[d] - 1) / st.cdims[d];
        u64 md = d < (int)space.maxdims.size() ? space.maxdims[d] : space.dims[d];
        maxg[d] = md == UNDEF ? UNDEF : std::max<u64>(1, (md + st.cdims[d] - 1) / st.cdims[d]);
    }
    if (st.addr == UNDEF) {
        return;
    }
    bool filt = !filters.empty();
    const size_t least = f->so + (filt ? 5 : 0);       // an array element: address, and size and mask
    switch (st.idx) {
        case 0:
            btree1Walk(f, st.addr, r, chunks, st.cdims, treenodes);
            break;
        case 1: {
            Chunk c;
            c.addr = st.addr;
            c.size = (st.lflags & 2) ? st.sfsize : cb;
            c.mask = st.smask;
            chunks[std::vector<u64>(r, 0)] = c;
            break;
        }
        case 2: {     // implicit: every chunk of the max grid, in order
            u64 n = 1;
            for (int d = 0; d < r; d++) {
                n = n > f->fileSize() / maxg[d] ? UNDEF : n * maxg[d];
            }
            if (n > f->fileSize() / std::max<u64>(1, cb)) {      // all of them are allocated
                fail("bad implicit chunk index");
            }
            std::vector<u64> sc;
            for (u64 i = 0; i < n; i++) {
                scaledFromIndex(i, maxg, sc);
                bool in = true;
                for (int d = 0; d < r; d++) {
                    in &= sc[d] < curg[d];
                }
                if (!in) {
                    continue;
                }
                Chunk c;
                c.addr = st.addr + i * cb;
                c.size = cb;
                chunks[sc] = c;
            }
            break;
        }
        case 3: {     // fixed array
            Bytes t;
            size_t hs = 4 + 1 + 1 + 1 + 1 + f->sl + f->so + 4;
            const u8* p = f->view(st.addr, hs, t);
            Rd h = f->rd(p, hs);
            h.sig("FAHD");
            h.skip(2);
            size_t esz = h.u1();
            int pbits = h.u1();
            u64 nent = h.len();
            u64 dba = h.addr();
            if (esz < least || pbits > 32 || nent > f->fileSize() / esz) {
                fail("bad fixed array header");
            }
            size_t pre = 4 + 1 + 1 + f->so;
            u64 psz = 1ull << pbits;
            std::vector<u64> sc;
            auto emit = [&](u64 i, const Chunk & c) {
                scaledFromIndex(i, maxg, sc);
                chunks[sc] = c;
            };
            if (nent <= psz) {
                Bytes t2;
                const u8* q = f->view(dba, pre + nent * esz + 4, t2);
                if (memcmp(q, "FADB", 4)) {
                    fail("bad fixed array data block");
                }
                readElems(f, q + pre, memsz(nent), esz, filt, 0, emit);
            } else {
                u64 np = (nent + psz - 1) / psz;
                size_t bm = memsz((np + 7) / 8);
                Bytes t2;
                const u8* q = f->view(dba, pre + bm, t2);
                if (memcmp(q, "FADB", 4)) {
                    fail("bad fixed array data block");
                }
                Bytes bits(q + pre, q + pre + bm);
                u64 pa = dba + pre + bm + 4;
                for (u64 pg = 0; pg < np; pg++) {
                    u64 ne = std::min(psz, nent - pg * psz);
                    if (bits[memsz(pg / 8)] & (0x80 >> (pg % 8))) {
                        Bytes t3;
                        const u8* e = f->view(pa, ne * esz, t3);
                        readElems(f, e, memsz(ne), esz, filt, pg * psz, emit);
                    }
                    pa += psz * esz + 4;
                }
            }
            break;
        }
        case 4: {     // extensible array
            Bytes t;
            size_t hs = 4 + 1 + 1 + 6 + 6 * f->sl + f->so + 4;
            const u8* p = f->view(st.addr, hs, t);
            Rd h = f->rd(p, hs);
            h.sig("EAHD");
            h.skip(2);
            size_t esz = h.u1();
            int maxbits = h.u1();
            u64 ibe = h.u1();
            u64 dbmin = h.u1();
            u64 sbminp = h.u1();
            int pgbits = h.u1();
            for (int i = 0; i < 4; i++) {
                h.len();
            }
            u64 maxidx = h.len();
            h.len();
            u64 iba = h.addr();
            if (iba == UNDEF) {
                break;
            }
            if (esz < least || maxbits > 64 || !dbmin || sbminp < 2 || pgbits > 32 || log2floor(dbmin) > maxbits) {
                fail("bad extensible array header");
            }
            int nsblks = 1 + (maxbits - log2floor(dbmin));
            std::vector<u64> sndb(nsblks), snel(nsblks), sstart(nsblks), sdblk(nsblks);
            u64 si = 0, sd = 0;
            for (int u = 0; u < nsblks; u++) {
                sndb[u] = 1ull << (u / 2);
                snel[u] = (1ull << ((u + 1) / 2)) * dbmin;
                sstart[u] = si;
                sdblk[u] = sd;
                si += sndb[u] * snel[u];
                sd += sndb[u];
            }
            int ibnsb = 2 * log2floor(sbminp);
            size_t ndba = memsz(2 * (sbminp - 1));
            size_t nsba = nsblks > ibnsb ? nsblks - ibnsb : 0;
            int aoff = (maxbits + 7) / 8;
            u64 pgn = 1ull << pgbits;
            // swizzled grid: unlimited dim first
            int ud = 0;
            for (int d = 0; d < r; d++)
                if (space.maxdims[d] == UNDEF) {
                    ud = d;
                    break;
                }
            std::vector<u64> sg;
            sg.push_back(1);
            for (int d = 0; d < r; d++)
                if (d != ud) {
                    sg.push_back(maxg[d]);
                }
            sg[0] = UNDEF;
            std::vector<u64> sc, ss;
            auto emit = [&](u64 i, const Chunk & c) {
                // unswizzle via mixed radix with unbounded leading digit
                ss.assign(r, 0);
                u64 x = i;
                for (int d = r - 1; d >= 1; d--) {
                    ss[d] = x % sg[d];
                    x /= sg[d];
                }
                ss[0] = x;
                sc.assign(r, 0);
                sc[ud] = ss[0];
                int k = 1;
                for (int d = 0; d < r; d++)
                    if (d != ud) {
                        sc[d] = ss[k++];
                    }
                chunks[sc] = c;
            };
            Bytes ti;
            size_t ibsz = memsz(4 + 2 + f->so + ibe * esz + ((u64)ndba + nsba) * f->so + 4);
            const u8* ib = f->view(iba, ibsz, ti);
            if (memcmp(ib, "EAIB", 4)) {
                fail("bad extensible array index block");
            }
            const u8* q = ib + 6 + f->so;
            readElems(f, q, (size_t)std::min<u64>(ibe, maxidx), esz, filt, 0, emit);
            q += ibe * esz;
            std::vector<u64> dba(ndba), sba(nsba);
            for (size_t i = 0; i < ndba; i++) {
                dba[i] = getle(q + i * f->so, f->so);
            }
            q += ndba * f->so;
            for (size_t i = 0; i < nsba; i++) {
                sba[i] = getle(q + i * f->so, f->so);
            }
            auto udef = [&](u64 a) {
                return a == UNDEF || (f->so < 8 && a == (UNDEF >> (64 - 8 * f->so)));
            };
            auto dblock = [&](u64 a, u64 nel, u64 base) {
                if (udef(a) || base >= maxidx) {
                    return;
                }
                size_t pre = 4 + 2 + f->so + aoff;
                if (nel <= pgn) {
                    Bytes t2;
                    const u8* e = f->view(a, pre + nel * esz, t2);
                    if (memcmp(e, "EADB", 4)) {
                        fail("bad extensible array data block");
                    }
                    readElems(f, e + pre, memsz(nel), esz, filt, ibe + base, emit);
                } else {
                    u64 pa = a + pre + 4;
                    for (u64 pg = 0; pg * pgn < nel; pg++) {
                        Bytes t2;
                        const u8* e = f->view(pa, pgn * esz, t2);
                        readElems(f, e, memsz(pgn), esz, filt, ibe + base + pg * pgn, emit);
                        pa += pgn * esz + 4;
                    }
                }
            };
            for (int s = 0; s < nsblks; s++) {
                if (ibe + sstart[s] >= maxidx) {
                    break;
                }
                if (s < ibnsb) {
                    for (u64 j = 0; j < sndb[s]; j++) {
                        dblock(dba[memsz(sdblk[s] + j)], snel[s], sstart[s] + j * snel[s]);
                    }
                } else {
                    u64 sa = sba[s - ibnsb];
                    if (udef(sa)) {
                        continue;
                    }
                    size_t npg = snel[s] > pgn ? memsz(snel[s] / pgn) : 0;
                    size_t bm = npg ? memsz(sndb[s] * ((npg + 7) / 8)) : 0;
                    size_t pre = 4 + 2 + f->so + aoff;
                    Bytes t2;
                    const u8* e = f->view(sa, pre + bm + sndb[s] * f->so, t2);
                    if (memcmp(e, "EASB", 4)) {
                        fail("bad extensible array super block");
                    }
                    for (u64 j = 0; j < sndb[s]; j++) {
                        dblock(getle(e + pre + bm + j * f->so, f->so), snel[s], sstart[s] + j * snel[s]);
                    }
                }
            }
            break;
        }
        case 5: {     // v2 B-tree
            bt2Iterate(f, st.addr, [&](const u8 * rec, size_t rl) {
                Chunk c;
                c.addr = getle(rec, f->so);
                size_t o = f->so;
                if (filt) {
                    size_t ls = rl - f->so - 4 - 8 * r;
                    c.size = getle(rec + o, (int)ls);
                    o += ls;
                    c.mask = (u32)getle(rec + o, 4);
                    o += 4;
                } else {
                    c.size = cb;
                }
                std::vector<u64> sc(r);
                for (int d = 0; d < r; d++) {
                    sc[d] = getle(rec + o + 8 * d, 8);
                }
                chunks[sc] = c;
            });
            break;
        }
    }
    if (!filt) {
        for (auto it = chunks.begin(); it != chunks.end(); ++it) {
            if (it->second.size == 0) {
                it->second.size = cb;
            }
        }
    }
}

/* ---------------------------------------------------------------- B-tree v1 writer */
/* nodes: the blocks of the tree that this one replaces, and then those of this one */
static u64 writeChunkTree(File* f, const std::map<std::vector<u64>, Chunk>& ch, const std::vector<u64>& cd, u32 esize, std::vector<u64>& nodes) {
    if (ch.empty()) {
        return UNDEF;
    }
    int rank = (int)cd.size();
    size_t K2 = 2 * memsz(f->chunkK);
    size_t ks = 8 + 8 * (rank + 1);
    size_t nodesz = 8 + 2 * f->so + K2 * f->so + (K2 + 1) * ks;
    struct Ent {
        std::vector<u64> key;   // scaled (rank)
        u64 size;
        u32 mask;
        u64 addr;
    };
    std::vector<Ent> level;
    for (auto it = ch.begin(); it != ch.end(); ++it) {
        Ent e = {it->first, it->second.size, it->second.mask, it->second.addr};
        level.push_back(e);
    }
    std::vector<u64> rkey = ch.rbegin()->first;   // right-most key: last + 1 in every dim
    for (int d = 0; d < rank; d++) {
        rkey[d]++;
    }
    int lvl = 0;
    size_t used = 0;
    for (;;) {
        size_t nn = (level.size() + K2 - 1) / K2;
        std::vector<u64> addrs(nn);
        for (size_t i = 0; i < nn; i++) {
            if (used == nodes.size()) {
                nodes.push_back(f->alloc(nodesz));
            }
            addrs[i] = nodes[used++];
        }
        std::vector<Ent> up;
        for (size_t i = 0; i < nn; i++) {
            size_t b = i * K2, e = std::min(level.size(), b + K2);
            Wr w(f->so, f->sl);
            w.sig("TREE");
            w.u1(1);
            w.u1(lvl);
            w.u2(e - b);
            w.addr(i ? addrs[i - 1] : UNDEF);
            w.addr(i + 1 < nn ? addrs[i + 1] : UNDEF);
            auto key = [&](const std::vector<u64>& sc, u64 sz, u32 mk, bool right) {
                w.u4(sz);
                w.u4(mk);
                for (int d = 0; d < rank; d++) {
                    w.u8_(sc[d] * cd[d]);
                }
                w.u8_(right ? esize : 0);
            };
            for (size_t k = b; k < e; k++) {
                key(level[k].key, lvl ? 0 : level[k].size, lvl ? 0 : level[k].mask, false);
                w.addr(level[k].addr);
            }
            if (e < level.size()) {
                key(level[e].key, 0, 0, false);
            } else {
                key(rkey, 0, 0, true);
            }
            w.zeros(nodesz - w.size());
            f->write(addrs[i], w.b.data(), w.size(), true);
            Ent u = {level[b].key, 0, 0, addrs[i]};
            up.push_back(u);
        }
        if (nn == 1) {
            return addrs[0];
        }
        level.swap(up);
        lvl++;
    }
}

/* ---------------------------------------------------------------- I/O engine */
static inline u64 lin(const u64* c, const std::vector<u64>& dims) {
    u64 o = 0;
    for (size_t d = 0; d < dims.size(); d++) {
        o = o * dims[d] + c[d];
    }
    return o;
}

static bool linearSel(const Shape& m, u64& base) {
    base = 0;
    if (m.sel == SEL_ALL || m.rank() == 0) {
        return m.sel != SEL_NONE;
    }
    std::vector<u64> s, c;
    if (!m.box(s, c)) {
        return false;
    }
    int r = m.rank(), k = r - 1;
    while (k > 0 && c[k] == m.dims[k]) {
        k--;
    }
    for (int d = 0; d < k; d++)
        if (c[d] != 1) {
            return false;
        }
    base = lin(s.data(), m.dims);
    return true;
}

/* memory side of a general transfer: ordinal -> memory element offset */
struct MemMap {
    std::vector<u64> off, ord;   // runs: memory offset and starting ordinal
    bool linear = false;
    u64 base = 0;
    MemMap(const Shape& m) {
        if (linearSel(m, base)) {
            linear = true;
            return;
        }
        u64 o = 0;
        int r = m.rank();
        m.rows([&](const u64 * c, u64 l) {
            u64 mo = r ? lin(c, m.dims) : 0;
            if (!off.empty() && off.back() + (o - ord.back()) == mo) {
                o += l;
                return;
            }
            off.push_back(mo);
            ord.push_back(o);
            o += l;
        });
        ord.push_back(o);
    }
    template<class F> void each(u64 o, u64 n, F fn) const {
        if (linear) {
            fn(base + o, (u64)0, n);
            return;
        }
        size_t k = std::upper_bound(ord.begin(), ord.end(), o) - ord.begin() - 1;
        u64 done = 0;
        while (done < n && k < off.size()) {
            u64 inrun = o + done - ord[k];
            u64 take = std::min(n - done, ord[k + 1] - ord[k] - inrun);
            fn(off[k] + inrun, done, take);
            done += take;
            k++;
        }
    }
};

struct Piece {
    u64 coff, ord, n;
};

/* a range of the file to copy into from several threads (p is null: write calls do as well) */
static const u64 MAP_BYTES = LIMIT(8u << 20, 512);
struct OutMap {
    File* f;
    u64 a, n;
    u8* p;
    OutMap(File* f_, u64 a_, u64 n_, bool want) : f(f_), a(a_), n(n_), p(want && n_ >= MAP_BYTES && nthreads() > 1 ? f_->mapOut(a_, n_) : nullptr) {}
    OutMap(const OutMap&) = delete;
    OutMap& operator=(const OutMap&) = delete;
    ~OutMap() {
        if (p) {
            f->unmapOut(p, a, n);
        }
    }
};

/* ---- decoded chunks in memory ----
 * A chunk that is used in part stays decoded, and its changes stay in memory until the file is
 * flushed, the chunk is asked for as it is stored, or there are too many of them. */
u64 g_cachebytes = 64u << 20;

std::shared_ptr<Cached> Dataset::cached(const std::vector<u64>& sc) {
    std::lock_guard<std::mutex> lk(mtx);
    auto it = cache.find(sc);
    if (it == cache.end()) {
        return nullptr;
    }
    std::lock_guard<std::mutex> l2(node->f->cmtx);
    it->second->used = ++node->f->tick;
    return it->second;
}

void Dataset::keep(const std::vector<u64>& sc, const std::shared_ptr<Cached>& c) {
    std::lock_guard<std::mutex> lk(mtx);
    std::shared_ptr<Cached>& e = cache[sc];
    std::lock_guard<std::mutex> l2(node->f->cmtx);
    node->f->cachesz += c->data.size() - (e ? e->data.size() : 0);
    c->used = ++node->f->tick;
    e = c;
}

/* counts a chunk among the finished ones, or no more; the caller holds cmtx or is alone */
static void finished(File* f, Cached& c, bool yes) {
    if (c.full != yes) {
        c.full = yes;
        f->fullsz += yes ? c.data.size() : (u64)0 - c.data.size();
        f->fulls += yes ? 1 : (u64)0 - 1;
    }
    if (!yes) {
        c.put = 0;
    }
}

void Dataset::dropChunk(const std::vector<u64>& sc) {
    std::lock_guard<std::mutex> lk(mtx);
    auto it = cache.find(sc);
    if (it != cache.end()) {
        std::lock_guard<std::mutex> l2(node->f->cmtx);
        node->f->cachesz -= it->second->data.size();
        finished(node->f, *it->second, false);
        cache.erase(it);
    }
}

/* a chunk goes through the filters and to its place in the file, or to a new one. raw is used up.
 * m guards the chunk table and the file's free space: several threads may store chunks at once */
void Dataset::storeChunk(const std::vector<u64>& sc, Bytes& raw, std::mutex& m) {
    File* f = node->f;
    if (f->jw) {
        Chunk c;
        jdPack(*this, sc, raw, c);
        {
            std::lock_guard<std::mutex> lk(m);
            auto it = chunks.find(sc);
            if (it != chunks.end()) {
                f->release(it->second.addr, it->second.size);
            }
            c.addr = f->alloc(raw.size());
            c.size = raw.size();
            idirty = true;
            chunks[sc] = c;
        }
        f->write(c.addr, raw.data(), raw.size());
        return;
    }
    u32 mask = 0;
    if (!filters.empty()) {
        applyFilters(filters, raw, mask, ftype->size);
    }
    Chunk c;
    {
        std::lock_guard<std::mutex> lk(m);
        auto it = chunks.find(sc);
        const bool exists = it != chunks.end() && it->second.addr != UNDEF;
        const Chunk old = exists ? it->second : Chunk();
        c = old;
        if (exists && raw.size() <= old.size) {
            c.size = filters.empty() ? old.size : raw.size();
        } else {
            if (st.idx == 2) {
                fail("implicit chunk index: chunk missing");
            }
            if (exists) {
                f->release(old.addr, old.size);
            }
            c.addr = f->alloc(raw.size());
            c.size = raw.size();
        }
        c.mask = mask;
        idirty |= c.addr != old.addr || c.size != old.size || mask != old.mask || !exists;
        chunks[sc] = c;
    }
    f->write(c.addr, raw.data(), raw.size());
}

void Dataset::storeChunks(std::vector<std::pair<std::vector<u64>, std::shared_ptr<Cached> > >& v) {
    std::mutex m;
    File* const f = node->f;
    if (filters.empty() && v.size() > 1 && st.idx != 2) {
        // new chunks that are stored as they are: side by side, copied from several threads
        const u64 size = v[0].second->data.size(), head = f->jw ? 32 : 0, step = (size + head + 7) / 8 * 8;
        std::vector<size_t> add;
        for (size_t i = 0; i < v.size(); i++) {
            if (!chunks.count(v[i].first) && (!f->jw || jdAsIs(*this, v[i].first))) {
                add.push_back(i);
            }
        }
        if (add.size() * step >= MAP_BYTES && (!f->jw || jdInFile(f, add.size() * step))) {
            auto last = chunks.lower_bound(v[add[0]].first);        // the chunk before these
            const bool next = last != chunks.begin() && (--last)->second.addr + last->second.size + 8 > f->eof && last->second.addr < f->eof;
            const u64 at = f->jw ? jdAlloc(f, add.size() * step, true, next) : f->alloc(add.size() * step);
            OutMap out(f, at, add.size() * step, true);
            for (size_t i = 0; i < add.size(); i++) {
                Chunk c;
                c.addr = at + i * step + head;
                c.size = size;
                c.mask = f->jw ? 1 : 0;
                chunks[v[add[i]].first] = c;
            }
            idirty = true;
            if (out.p) {
                pfor(add.size(), nthreads(), [&](size_t i) {
                    memcpy(out.p + i * step + head, v[add[i]].second->data.data(), memsz(size));
                    v[add[i]].second->dirty = false;
                });
            } else {
                for (size_t i = 0; i < add.size(); i++) {
                    f->write(at + i * step + head, v[add[i]].second->data.data(), memsz(size));
                    v[add[i]].second->dirty = false;
                }
            }
        }
    }
    const bool many = (!filters.empty() || f->jw) && v.size() > 1;
    pfor(v.size(), many ? std::min<int>(nthreads(), (int)v.size()) : 1, [&](size_t i) {
        if (filters.empty() && v[i].second->dirty && (!f->jw || jdAsIs(*this, v[i].first))) {
            storeChunk(v[i].first, v[i].second->data, m);       // its bytes are only read
        } else if (v[i].second->dirty) {
            Bytes raw(v[i].second->data);
            storeChunk(v[i].first, raw, m);
        }
        v[i].second->dirty = false;
    });
    for (auto& x : v) {
        finished(f, *x.second, false);
    }
}

void Dataset::syncChunks() {
    std::vector<std::pair<std::vector<u64>, std::shared_ptr<Cached> > > v;
    for (auto it = cache.begin(); it != cache.end(); ++it) {
        if (it->second->dirty) {
            v.push_back(*it);
        }
    }
    if (!v.empty()) {
        storeChunks(v);
    }
}

/* Too much in memory: the chunks that were not used for longest go, down to half of the limit, so
 * that the changed ones among them are compressed side by side. Finished chunks go much earlier, and
 * the next ones get their memory: new pages take about as long as writing them. */
static const u64 kFinished = LIMIT(16u << 20, 4000);
void File::trimCache() {
    if (jw) {
        jdSpill(this);
    }
    const bool done = fullsz > kFinished && fulls >= (u64)nthreads(), over = cachesz > g_cachebytes;
    if (!over && !done) {
        return;
    }
    std::vector<std::pair<u64, u64> > all;      // last use, size
    for (auto d = dsets.begin(); over && d != dsets.end(); ++d) {
        for (auto it = d->second->cache.begin(); it != d->second->cache.end(); ++it) {
            all.push_back(std::make_pair(it->second->used, (u64)it->second->data.size()));
        }
    }
    std::sort(all.begin(), all.end());
    u64 left = cachesz, before = 0;
    for (size_t i = 0; i < all.size() && left > g_cachebytes / 2; i++) {
        left -= all[i].second;
        before = all[i].first;
    }
    auto goes = [&](const Cached & c) {
        return (over && c.used <= before) || (done && c.full);
    };
    for (auto d = dsets.begin(); d != dsets.end(); ++d) {
        Dataset& ds = *d->second;
        std::vector<std::vector<u64> > drop;
        for (auto it = ds.cache.begin(); it != ds.cache.end(); ++it) {
            if (goes(*it->second)) {
                drop.push_back(it->first);
            }
        }
        std::vector<std::pair<std::vector<u64>, std::shared_ptr<Cached> > > v;
        for (auto it = ds.cache.begin(); it != ds.cache.end(); ++it) {
            if (it->second->dirty && goes(*it->second)) {
                v.push_back(*it);
            }
        }
        if (!v.empty()) {
            ds.storeChunks(v);
        }
        v.clear();                              // (these would keep the memory from being used again)
        for (const std::vector<u64>& sc : drop) {
            auto it = ds.cache.find(sc);
            cachesz -= it->second->data.size();
            finished(this, *it->second, false);
            if (it->second.use_count() == 1 && bufs.size() < 64) {
                bufs.push_back(Bytes());
                bufs.back().swap(it->second->data);
            }
            ds.cache.erase(it);
        }
    }
}

void Dataset::read(const Type& mt, const Shape& fsel, const Shape& msel, void* vbuf) {
    u8* buf = (u8*)vbuf;
    if (!extfile.empty()) {
        fail("external storage is not supported");
    }
    u64 n = fsel.nselected();
    if (n != msel.nselected()) {
        fail("file and memory selections have different sizes (%llu vs %llu)", (unsigned long long)n, (unsigned long long)msel.nselected());
    }
    if (n == UNDEF) {
        fail("an unlimited selection only describes virtual datasets");
    }
    if (!n) {
        return;
    }
    File* f = node->f;
    const Type& ft = *ftype;
    size_t fs = ft.size, ms = mt.size;
    bool noconv = !ft.hasvlen() && same(ft, mt);
    if (!noconv && !convertible(ft, mt)) {
        fail("cannot convert %s to %s", ft.desc().c_str(), mt.desc().c_str());
    }
    Conv cv;
    cv.f = f;
    cv.srcfile = true;
    auto xfer = [&](const u8 * s, u8 * d, u64 k) {
        if (noconv) {
            memcpy(d, s, memsz(k * fs));
        } else {
            cv.run(ft, s, mt, d, memsz(k));
        }
    };
    Bytes fillbuf;
    auto fillsrc = [&](u64 k) -> const u8* {
        if (fillbuf.size() < k * fs) {
            fillbuf.assign(memsz(k * fs), 0);
            if (!fill.empty())
                for (u64 i = 0; i < k; i++) {
                    memcpy(&fillbuf[memsz(i * fs)], fill.data(), fs);
                }
        }
        return fillbuf.data();
    };
    if (st.cls == 3) {
        virtualIO(mt, fsel, msel, buf, false);
        return;
    }
    JArray* const jd = node->jd.get();
    if (jd) {
        jdReady(*this);
    }
    int r = space.rank();
    MemMap mm(msel);
    std::vector<u64> bs, bc;
    bool isbox = fsel.box(bs, bc);

    if (st.cls != 2) {     // compact or contiguous: one flat byte range
        bool hasdata = st.cls == 0 || st.addr != UNDEF;
        u64 total = space.npoints() * fs;
        if (st.cls == 0 && st.inl.size() < total) {
            fail("compact data truncated");
        }
        auto srcAt = [&](u64 eoff, u64 k, Bytes & tmp) -> const u8* {
            if (!hasdata) {
                return fillsrc(k);
            }
            if (st.cls == 0) {
                return &st.inl[memsz(eoff * fs)];
            }
            return f->view(st.addr + eoff * fs, memsz(k * fs), tmp);
        };
        // gather (file element offset, ordinal, count)
        std::vector<Piece> segs;
        if (isbox && r > 0) {
            int j = r - 1;
            u64 L = bc[r - 1];
            while (j > 0 && bc[j] == space.dims[j]) {
                j--;
                L *= bc[j];
            }
            std::vector<u64> c(bs);
            u64 ord = 0;
            for (;;) {
                segs.push_back(Piece{lin(c.data(), space.dims), ord, L});
                ord += L;
                int d = j - 1;
                for (; d >= 0; d--) {
                    if (++c[d] < bs[d] + bc[d]) {
                        break;
                    }
                    c[d] = bs[d];
                }
                if (d < 0) {
                    break;
                }
            }
        } else {
            u64 ord = 0;
            fsel.rows([&](const u64 * c, u64 l) {
                u64 fo = r ? lin(c, space.dims) : 0;
                if (!segs.empty() && segs.back().coff + segs.back().n == fo) {
                    segs.back().n += l;
                } else {
                    segs.push_back(Piece{fo, ord, l});
                }
                ord += l;
            });
        }
        // split big segments for parallel copies
        const u64 SPLIT = ft.hasvlen() ? 8192 : (2u << 20) / (fs ? fs : 1) + 1;
        std::vector<Piece> work;
        for (size_t i = 0; i < segs.size(); i++) {
            for (u64 o = 0; o < segs[i].n; o += SPLIT) {
                work.push_back(Piece{segs[i].coff + o, segs[i].ord + o, std::min(SPLIT, segs[i].n - o)});
            }
        }
        const bool texts = ft.hasvlen() && n >= 20000;       // each thread has its place in the heap
        int nth = (n * fs >= (8u << 20) && !ft.hasvlen()) || texts ? nthreads() : 1;
        if (!hasdata) {
            fillsrc(SPLIT);
        } else if (st.cls != 0 && n * fs >= (1u << 20) && !segs.empty()) {
            // the whole range once, so the copies below run from the map (a file written since it was opened)
            u64 lo = segs[0].coff, hi = 0;
            for (const Piece& p : segs) {
                lo = std::min(lo, p.coff);
                hi = std::max(hi, p.coff + p.n);
            }
            f->cover(st.addr + lo * fs, (hi - lo) * fs);
        }
        pfor(work.size(), nth, [&](size_t i) {
            const Piece& p = work[i];
            Bytes tmp;
            const u8* s = srcAt(p.coff, p.n, tmp);
            mm.each(p.ord, p.n, [&](u64 mo, u64 so, u64 k) {
                xfer(s + so * fs, buf + mo * ms, k);
            });
        });
        return;
    }

    // chunked
    if (!jd) {
        loadChunks();
    }
    u64 cbytes = chunkBytes();
    // a chunk that this call does not read completely is kept, for the next call
    const bool keeps = (!filters.empty() || f->jw) && cbytes <= g_cachebytes / 2;
    const bool some = !cache.empty();       // asked for here: other threads add to it below
    auto getChunk = [&](const std::vector<u64>& sc, Bytes & tmp, bool all, std::shared_ptr<Cached>& hold) -> const u8* {
        if (some && (hold = cached(sc))) {
            return hold->data.data();
        }
        if (jd) {
            if (!jd->tile(sc, tmp)) {
                return nullptr;
            }
            if (!all && tmp.size() <= g_cachebytes / 2) {
                hold = std::make_shared<Cached>();
                hold->data.swap(tmp);
                keep(sc, hold);
                return hold->data.data();
            }
            return tmp.data();
        }
        auto it = chunks.find(sc);
        if (it == chunks.end() || it->second.addr == UNDEF) {
            return nullptr;
        }
        const Chunk& c = it->second;
        if (f->jw) {
            const u8* p = jdUnpack(*this, c, tmp);
            if (!all && keeps && p == tmp.data()) {
                hold = std::make_shared<Cached>();
                hold->data.swap(tmp);
                keep(sc, hold);
                return hold->data.data();
            }
            return p;
        }
        const u32 mask = chunkMask(sc, c);
        if (filters.empty() || mask == ~0u) {
            return f->view(c.addr, memsz(cbytes), tmp);
        }
        Bytes raw;
        const u8* p = f->view(c.addr, memsz(c.size), raw);
        tmp.assign(p, p + c.size);
        unfilter(filters, mask, tmp, memsz(cbytes));
        if (!all && keeps) {
            hold = std::make_shared<Cached>();
            hold->data.swap(tmp);
            keep(sc, hold);
            return hold->data.data();
        }
        return tmp.data();
    };
    std::vector<std::vector<u64> > tasks;
    std::vector<std::vector<Piece> > tpieces;
    if (isbox) {
        std::vector<u64> lo(r), hi(r), c(r);
        for (int d = 0; d < r; d++) {
            lo[d] = bs[d] / st.cdims[d];
            hi[d] = (bs[d] + bc[d] - 1) / st.cdims[d];
        }
        c = lo;
        for (;;) {
            tasks.push_back(c);
            int d = r - 1;
            for (; d >= 0; d--) {
                if (++c[d] <= hi[d]) {
                    break;
                }
                c[d] = lo[d];
            }
            if (d < 0) {
                break;
            }
        }
    } else {
        std::map<std::vector<u64>, std::vector<Piece> > pm;
        u64 ord = 0;
        std::vector<u64> sc(r), in(r);
        fsel.rows([&](const u64 * c, u64 l) {
            for (int d = 0; d < r - 1; d++) {
                sc[d] = c[d] / st.cdims[d];
                in[d] = c[d] % st.cdims[d];
            }
            u64 x = c[r - 1], e = x + l;
            while (x < e) {
                u64 cd = st.cdims[r - 1];
                sc[r - 1] = x / cd;
                in[r - 1] = x % cd;
                u64 k = std::min(e - x, cd - in[r - 1]);
                pm[sc].push_back(Piece{lin(in.data(), st.cdims), ord, k});
                ord += k;
                x += k;
            }
        });
        for (auto it = pm.begin(); it != pm.end(); ++it) {
            tasks.push_back(it->first);
            tpieces.push_back(std::vector<Piece>());
            tpieces.back().swap(it->second);
        }
    }
    bool heavy = !filters.empty() || n * fs > (32u << 20);
    int nth = (heavy && !ft.hasvlen()) ? std::min<int>(nthreads(), (int)tasks.size()) : 1;
    pfor(tasks.size(), nth, [&](size_t ti) {
        const std::vector<u64>& sc = tasks[ti];
        Bytes tmp;
        bool all = isbox;           // every element that the chunk has
        for (int d = 0; d < r && all; d++) {
            const u64 lo = sc[d] * st.cdims[d];
            all = bs[d] <= lo && bs[d] + bc[d] >= std::min(lo + st.cdims[d], space.dims[d]);
        }
        std::shared_ptr<Cached> hold;
        const u8* cdat = getChunk(sc, tmp, all, hold);
        u64 cel = cbytes / fs;
        Bytes fb;
        if (!cdat) {
            const u8* fp = fillsrc(0);
            (void)fp;
            fb.assign(memsz(cbytes), 0);
            if (!fill.empty())
                for (u64 i = 0; i < cel; i++) {
                    memcpy(&fb[memsz(i * fs)], fill.data(), fs);
                }
            cdat = fb.data();
        }
        if (!isbox) {
            const std::vector<Piece>& ps = tpieces[ti];
            for (size_t i = 0; i < ps.size(); i++) {
                const Piece& p = ps[i];
                mm.each(p.ord, p.n, [&](u64 mo, u64 so, u64 k) {
                    xfer(cdat + (p.coff + so) * fs, buf + mo * ms, k);
                });
            }
            return;
        }
        std::vector<u64> a(r), cnt(r), o(r);
        for (int d = 0; d < r; d++) {
            o[d] = sc[d] * st.cdims[d];
            a[d] = std::max(bs[d], o[d]);
            cnt[d] = std::min(bs[d] + bc[d], o[d] + st.cdims[d]) - a[d];
        }
        int j = r - 1;
        u64 L = cnt[r - 1];
        while (j > 0 && cnt[j] == st.cdims[j] && cnt[j] == bc[j]) {
            j--;
            L *= cnt[j];
        }
        std::vector<u64> c(a), ci(r), bi(r);
        for (;;) {
            for (int d = 0; d < r; d++) {
                ci[d] = c[d] - o[d];
                bi[d] = c[d] - bs[d];
            }
            u64 coff = lin(ci.data(), st.cdims), ord = lin(bi.data(), bc);
            mm.each(ord, L, [&](u64 mo, u64 so, u64 k) {
                xfer(cdat + (coff + so) * fs, buf + mo * ms, k);
            });
            int d = j - 1;
            for (; d >= 0; d--) {
                if (++c[d] < a[d] + cnt[d]) {
                    break;
                }
                c[d] = a[d];
            }
            if (d < 0) {
                break;
            }
        }
    });
    f->trimCache();
}

void Dataset::write(const Type& mt, const Shape& fsel, const Shape& msel, const void* vbuf) {
    const u8* buf = (const u8*)vbuf;
    File* f = node->f;
    if (!f->rw) {
        fail("file '%s' is opened read-only", f->path.c_str());
    }
    if (!extfile.empty()) {
        fail("external storage is not supported");
    }
    u64 n = fsel.nselected();
    if (n != msel.nselected()) {
        fail("file and memory selections have different sizes");
    }
    if (n == UNDEF) {
        fail("an unlimited selection only describes virtual datasets");
    }
    if (!n) {
        return;
    }
    if (st.cls == 3) {
        virtualIO(mt, fsel, msel, const_cast<u8*>(buf), true);
        return;
    }
    if (node->jd && (st.cls != 1 || st.addr == UNDEF || ftype->hasvlen())) {
        jdAdopt(*this);                 // else the elements lie in the file as in memory
    }
    const Type& ft = *ftype;
    size_t fs = ft.size, ms = mt.size;
    bool noconv = !ft.hasvlen() && same(ft, mt);
    if (!noconv && !convertible(mt, ft)) {
        fail("cannot convert %s to %s", mt.desc().c_str(), ft.desc().c_str());
    }
    Conv cv;
    cv.f = f;
    cv.dstfile = true;
    auto xfer = [&](const u8 * s, u8 * d, u64 k) {
        if (noconv) {
            memcpy(d, s, memsz(k * fs));
        } else {
            cv.run(mt, s, ft, d, memsz(k));
        }
    };
    int r = space.rank();
    MemMap mm(msel);
    std::vector<u64> bs, bc;
    bool isbox = fsel.box(bs, bc);
    auto fillpat = [&](u8 * d, u64 k) {
        if (fill.empty()) {
            memset(d, 0, memsz(k * fs));
        } else
            for (u64 i = 0; i < k; i++) {
                memcpy(d + i * fs, fill.data(), fs);
            }
    };

    if (st.cls != 2) {
        u64 total = space.npoints() * fs;
        if (st.cls == 1 && st.addr == UNDEF) {      // late allocation
            st.addr = f->jw ? jdAlloc(f, total, jdPlain(ft)) : f->alloc(total);
            st.size = total;
            // the fill is written only where this write does not cover the dataset
            Bytes z((size_t)std::min<u64>(n == space.npoints() ? 0 : total, 1u << 20));
            for (u64 o = 0; o < total && !z.empty(); o += z.size()) {
                u64 k = std::min<u64>(z.size(), total - o);
                fillpat(z.data(), k / fs);
                f->write(st.addr + o, z.data(), memsz(k));
            }
            node->find(M_LAYOUT)->data = encodeLayout(st);
            node->dirty = true;
        }
        std::vector<Piece> segs;
        u64 ord = 0;
        bool whole = fsel.sel == SEL_ALL && n == space.npoints();
        for (size_t i = 0; whole && i < fsel.offset.size(); i++) {
            whole = fsel.offset[i] == 0;
        }
        if (whole) {                // the whole dataset: one run (an N x 1 extent has N rows of one)
            segs.push_back(Piece{0, 0, n});
        } else {
            fsel.rows([&](const u64 * c, u64 l) {
                u64 fo = r ? lin(c, space.dims) : 0;
                if (!segs.empty() && segs.back().coff + segs.back().n == fo) {
                    segs.back().n += l;
                } else {
                    segs.push_back(Piece{fo, ord, l});
                }
                ord += l;
            });
        }
        Bytes tmp;
        for (size_t i = 0; i < segs.size(); i++) {
            const Piece& p = segs[i];
            {
                OutMap out(f, st.addr + p.coff * fs, p.n * fs, st.cls == 1 && !ft.hasvlen());
                if (out.p) {
                    const u64 part = (2u << 20) / fs + 1;
                    pfor(memsz((p.n + part - 1) / part), nthreads(), [&](size_t t) {
                        const u64 o = t * part;
                        mm.each(p.ord + o, std::min(part, p.n - o), [&](u64 mo, u64 so, u64 k) {
                            xfer(buf + mo * ms, out.p + (o + so) * fs, k);
                        });
                    });
                    continue;
                }
            }
            if (st.cls == 1 && noconv && mm.linear) {    // the caller's buffer as it is: one write
                f->write(st.addr + p.coff * fs, buf + (mm.base + p.ord) * ms, memsz(p.n * fs));
                continue;
            }
            const u64 STEP = std::max<u64>(1, (16u << 20) / fs);
            for (u64 o = 0; o < p.n; o += STEP) {
                u64 k = std::min(STEP, p.n - o);
                tmp.resize(memsz(k * fs));
                mm.each(p.ord + o, k, [&](u64 mo, u64 so, u64 kk) {
                    xfer(buf + mo * ms, &tmp[memsz(so * fs)], kk);
                });
                if (st.cls == 0) {
                    memcpy(&st.inl[memsz((p.coff + o) * fs)], tmp.data(), tmp.size());
                } else {
                    f->write(st.addr + (p.coff + o) * fs, tmp.data(), tmp.size());
                }
            }
        }
        if (st.cls == 0) {
            node->find(M_LAYOUT)->data = encodeLayout(st);
            node->dirty = true;
        }
        if (f->jw) {
            f->trimCache();
        }
        return;
    }

    loadChunks();
    if (st.idx != 2) {
        filterEdges();
    }
    u64 cbytes = chunkBytes(), cel = cbytes / fs;
    // pieces per chunk (general and box selections alike)
    std::map<std::vector<u64>, std::vector<Piece> > pm;
    {
        u64 ord = 0;
        std::vector<u64> sc(r), in(r);
        fsel.rows([&](const u64 * c, u64 l) {
            for (int d = 0; d < r - 1; d++) {
                sc[d] = c[d] / st.cdims[d];
                in[d] = c[d] % st.cdims[d];
            }
            u64 x = c[r - 1], e = x + l;
            while (x < e) {
                u64 cd = st.cdims[r - 1];
                sc[r - 1] = x / cd;
                in[r - 1] = x % cd;
                u64 k = std::min(e - x, cd - in[r - 1]);
                std::vector<Piece>& v = pm[sc];
                u64 co = lin(in.data(), st.cdims);
                if (!v.empty() && v.back().coff + v.back().n == co && v.back().ord + v.back().n == ord) {
                    v.back().n += k;
                } else {
                    v.push_back(Piece{co, ord, k});
                }
                ord += k;
                x += k;
            }
        });
    }
    (void)isbox;
    std::vector<std::vector<u64> > tasks;
    std::vector<std::vector<Piece>*> tp;
    for (auto it = pm.begin(); it != pm.end(); ++it) {
        tasks.push_back(it->first);
        tp.push_back(&it->second);
    }
    bool heavy = !filters.empty() || n * fs > (32u << 20) || (f->jw && tasks.size() * cbytes > (1u << 20));
    int nth = (heavy && !ft.hasvlen()) ? std::min<int>(nthreads(), (int)tasks.size()) : 1;
    bool grows = false;                     // the last chunks may get more elements later
    for (int d = 0; d < r; d++) {
        grows |= memsz(d) < space.maxdims.size() && space.maxdims[d] != space.dims[d];
    }
    const bool keeps = cbytes <= g_cachebytes / 2;
    auto validOf = [&](const std::vector<u64>& sc) {
        u64 v = 1;
        for (int d = 0; d < r; d++) {
            v *= std::min(st.cdims[d], space.dims[d] - sc[d] * st.cdims[d]);
        }
        return v;
    };
    // new chunks, complete and not filtered: one range of the file, filled from several threads
    const u64 head = f->jw ? 32 : 0, step = (cbytes + head + 7) / 8 * 8;     // head: of each array in a document
    bool fresh = (!f->jw || (jdNumber(ft) && fs > 1)) && filters.empty() && !ft.hasvlen() && cache.empty() && st.idx != 2 && tasks.size() * step >= MAP_BYTES
                 && (!f->jw || jdInFile(f, tasks.size() * step));
    for (size_t t = 0; fresh && t < tasks.size(); t++) {
        u64 got = 0;
        for (const Piece& p : *tp[t]) {
            got += p.n;
        }
        fresh = got == validOf(tasks[t]) && !chunks.count(tasks[t]);
    }
    if (fresh) {
        const u64 at = f->jw ? jdAlloc(f, tasks.size() * step, true) : f->alloc(tasks.size() * step);
        OutMap out(f, at, tasks.size() * step, true);
        std::vector<Chunk> made(tasks.size());
        if (out.p || f->jw) {                       // without a map: one chunk after the other through a buffer
            Bytes one(out.p ? 0 : memsz(step), 'N');
            pfor(tasks.size(), out.p ? nthreads() : 1, [&](size_t t) {
                const bool cut = f->jw && validOf(tasks[t]) < cel;
                Bytes full(cut ? memsz(cbytes) : 0);
                u8* const place = out.p ? out.p + t * step : one.data();
                u8* const to = cut ? full.data() : place + head;
                if (validOf(tasks[t]) < cel) {
                    fillpat(to, cel);
                }
                for (const Piece& p : *tp[t]) {
                    mm.each(p.ord, p.n, [&](u64 mo, u64 so, u64 k) {
                        xfer(buf + mo * ms, to + (p.coff + so) * fs, k);
                    });
                }
                made[t].addr = at + t * step + head;
                made[t].size = cut ? jdClip(*this, tasks[t], to, place + head, made[t].ext) : cbytes;
                made[t].mask = f->jw ? 1 : 0;
                if (!out.p) {
                    f->write(at + t * step, place, memsz(step));
                }
            });
            for (size_t t = 0; t < tasks.size(); t++) {
                chunks[tasks[t]] = made[t];
            }
            idirty = true;
            return;
        }
        f->release(at, tasks.size() * step);
    }
    const bool some = !cache.empty();
    std::mutex wm;
    pfor(tasks.size(), nth, [&](size_t ti) {
        const std::vector<u64>& sc = tasks[ti];
        const std::vector<Piece>& ps = *tp[ti];
        u64 valid = validOf(sc), got = 0;
        for (size_t i = 0; i < ps.size(); i++) {
            got += ps[i].n;
        }
        const bool all = got >= valid && (valid == cel || !grows);
        std::shared_ptr<Cached> c = some ? cached(sc) : nullptr;
        if (!c) {
            c = std::make_shared<Cached>();
            {
                std::lock_guard<std::mutex> lk(f->cmtx);
                if (!f->bufs.empty() && f->bufs.back().size() == cbytes) {
                    c->data.swap(f->bufs.back());
                    f->bufs.pop_back();
                }
            }
            const bool cleared = c->data.empty();       // by resize
            Chunk old;
            if (got < valid) {
                std::lock_guard<std::mutex> lk(wm);
                auto it = chunks.find(sc);
                if (it != chunks.end()) {
                    old = it->second;
                }
            }
            if (old.addr != UNDEF && f->jw) {
                const u8* p = jdUnpack(*this, old, c->data);
                if (p != c->data.data()) {
                    c->data.assign(p, p + cbytes);
                }
            } else if (old.addr != UNDEF) {
                Bytes raw;
                const u8* p = f->view(old.addr, memsz(old.size), raw);
                c->data.assign(p, p + old.size);
                if (!filters.empty()) {
                    unfilter(filters, old.mask, c->data, memsz(cbytes));
                }
            } else {
                c->data.resize(memsz(cbytes));
                if (got < cel && !(cleared && fill.empty())) {
                    fillpat(c->data.data(), cel);
                }
            }
            if (!all && keeps) {
                keep(sc, c);
            }
        } else if (all) {
            dropChunk(sc);
        }
        for (size_t i = 0; i < ps.size(); i++) {
            const Piece& p = ps[i];
            mm.each(p.ord, p.n, [&](u64 mo, u64 so, u64 k) {
                xfer(buf + mo * ms, &c->data[memsz((p.coff + so) * fs)], k);
            });
        }
        if (all || !keeps) {
            storeChunk(sc, c->data, wm);
        } else {
            c->dirty = true;
            c->put += got;
            if (c->put >= valid && !c->full && valid == cel) {
                std::lock_guard<std::mutex> lk(f->cmtx);
                finished(f, *c, true);
            }
        }
    });
    f->trimCache();
}

void Dataset::flush() {
    if (st.cls == 2) {
        syncChunks();
    }
    if (!idirty || st.cls != 2) {
        return;
    }
    File* f = node->f;
    if (f->jw) {
        return;                     // the document's writer lists the chunks
    }
    if (st.idx == 2) {
        idirty = false;
        return;
    }
    st.addr = writeChunkTree(f, chunks, st.cdims, (u32)ftype->size, treenodes);
    st.idx = 0;
    st.ver = 3;
    st.esize = (u32)ftype->size;
    Msg* m = node->find(M_LAYOUT);
    m->data = encodeLayout(st);
    node->dirty = true;
    idirty = false;
}

/* before the extent becomes nd: the fill value for the elements that go but whose chunk stays, so
 * that they do not come back when the dataset grows again */
void Dataset::fillOutside(const std::vector<u64>& nd) {
    const int r = space.rank();
    const TypeP mt = memLayout(ftype);
    Bytes one(mt->size, 0);
    if (!fill.empty()) {
        Conv c;
        c.f = node->f;
        c.srcfile = true;
        c.run(*ftype, fill.data(), *mt, one.data(), 1);
    }
    std::vector<std::vector<u64> > stay;
    for (auto it = chunks.begin(); it != chunks.end(); ++it) {
        bool in = true, cut = false;
        for (int d = 0; d < r; d++) {
            const u64 lo = it->first[d] * st.cdims[d];
            in &= lo < nd[d];
            cut |= nd[d] < std::min(lo + st.cdims[d], space.dims[d]);
        }
        if (in && cut) {
            stay.push_back(it->first);
        }
    }
    Bytes buf;
    for (const std::vector<u64>& sc : stay) {
        for (int k = 0; k < r; k++) {             // the slab past the new end of dimension k
            Slab b;
            b.op = OP_SET;
            u64 n = 1;
            for (int d = 0; d < r; d++) {
                const u64 lo = sc[d] * st.cdims[d], end = std::min(lo + st.cdims[d], space.dims[d]);
                const u64 from = d == k ? std::max(lo, nd[d]) : lo;
                b.start.push_back(from);
                b.block.push_back(end > from ? end - from : 0);
                b.stride.push_back(1);
                b.count.push_back(1);
                n *= b.block[d];
            }
            if (!n) {
                continue;
            }
            Shape fs = space, ms;
            fs.sel = SEL_HYPER;
            fs.slabs.assign(1, b);
            ms.dims.assign(1, n);
            ms.maxdims = ms.dims;
            while (buf.size() < n * one.size()) {
                buf.insert(buf.end(), one.begin(), one.end());
            }
            write(*mt, fs, ms, buf.data());
        }
    }
    reclaim(*mt, one.data(), 1);
}

void Dataset::extend(const std::vector<u64>& nd) {
    if (node->jd) {
        if (nd == space.dims) {
            return;
        }
        jdAdopt(*this);
    }
    if (nd.size() != space.dims.size()) {
        fail("rank mismatch in extent change");
    }
    for (size_t d = 0; d < nd.size(); d++) {
        u64 mx = d < space.maxdims.size() ? space.maxdims[d] : space.dims[d];
        if (mx != UNDEF && nd[d] > mx) {
            fail("new extent exceeds the maximum dimension");
        }
    }
    if (st.cls != 2) {
        if (nd != space.dims) {
            fail("only chunked datasets can change extent");
        }
        return;
    }
    loadChunks();
    if (st.idx != 2 && nd != space.dims) {
        filterEdges();
    }
    if (st.idx == 2 || st.idx == 3) {    // fixed-size indices: keep data, index stays valid
        for (size_t d = 0; d < nd.size(); d++)
            if (nd[d] > space.dims[d] && space.maxdims[d] == UNDEF) {
                fail("cannot grow a fixed-index dataset");
            }
    }
    bool shrink = false;
    for (size_t d = 0; d < nd.size(); d++) {
        shrink |= nd[d] < space.dims[d];
    }
    if (shrink) {
        syncChunks();               // every chunk is in the table
        fillOutside(nd);
    }
    space.dims = nd;
    if (shrink) {
        for (auto it = chunks.begin(); it != chunks.end();) {
            bool out = false;
            for (size_t d = 0; d < nd.size(); d++) {
                out |= it->first[d] * st.cdims[d] >= nd[d];
            }
            if (out) {
                dropChunk(it->first);
                node->f->release(it->second.addr, it->second.size);
                chunks.erase(it++);
                idirty = true;
            } else {
                ++it;
            }
        }
    }
    Msg* m = node->find(M_SPACE);
    Shape s = space;
    s.sel = SEL_ALL;
    m->data = encodeShape(s, node->f->sl);
    node->dirty = true;
}

u64 Dataset::storageSize() {
    syncChunks();
    if (st.cls == 0) {
        return st.inl.size();
    }
    if (st.cls == 1) {
        return st.addr == UNDEF ? 0 : st.size;
    }
    if (st.cls == 3) {
        return 0;
    }
    loadChunks();
    u64 s = 0;
    for (auto it = chunks.begin(); it != chunks.end(); ++it) {
        s += it->second.size;
    }
    return s;
}

/* ---------------------------------------------------------------- creation */
void describe(Dataset& d) {
    Node& n = *d.node;
    Shape s = d.space;
    s.sel = SEL_ALL;
    Wr t;
    encodeType(t, *d.ftype);
    n.add(M_SPACE, encodeShape(s));
    n.add(M_DTYPE, t.b, 1);
    n.add(M_FILL, encodeFill(d.alloct, d.fillt, !d.fill.empty(), d.fill, false), 1);
    n.add(M_LAYOUT, encodeLayout(d.st));
    if (!d.filters.empty()) {
        n.add(M_FILTER, encodeFilters(d.filters));
    }
}

DatasetP createDataset(File* f, const TypeP& mtype, const Shape& sp, const DCreate& opt, NodeP& out) {
    TypeP ft = fileLayout(mtype);
    if (f->jw) {
        ft = jdStorage(ft);
    }
    int r = sp.rank();
    bool unlim = false;
    for (int d = 0; d < r; d++)
        if (d < (int)sp.maxdims.size() && sp.maxdims[d] != sp.dims[d]) {
            unlim = true;
        }
    int layout = opt.layout;
    if (layout == 3 && f->jw) {
        fail("a JData file cannot hold a virtual dataset");
    }
    if (layout == 3 && !opt.filters.empty()) {
        fail("virtual datasets cannot have filters");
    }
    if (layout < 0) {
        layout = (unlim || !opt.filters.empty() || !opt.chunk.empty()) ? 2 : 1;
    }
    if ((unlim || !opt.filters.empty()) && layout != 2 && layout != 3) {
        fail("extendible or filtered datasets must be chunked");
    }
    if (layout == 2 && r == 0) {
        fail("scalar datasets cannot be chunked");
    }
    Store st;
    st.cls = layout;
    st.ver = 3;
    st.esize = (u32)ft->size;
    u64 total = ft->size;
    for (size_t d = 0; d < sp.dims.size(); d++) {
        if (sp.dims[d] && total > (UNDEF >> 1) / sp.dims[d] && sp.npoints()) {
            fail("the dataset is too large");
        }
        total *= sp.dims[d];
    }
    total = sp.npoints() ? total : 0;
    if (layout == 2) {
        st.cdims = opt.chunk;
        if (st.cdims.empty()) {     // pick ~1 MiB chunks
            st.cdims.resize(r);
            for (int d = 0; d < r; d++) {
                u64 v = sp.dims[d];
                if (sp.maxdims.size() > memsz(d) && sp.maxdims[d] == UNDEF && v < 64) {
                    v = 1024;
                }
                st.cdims[d] = std::max<u64>(1, v);
            }
            for (int k = 0; ; k = (k + 1) % r) {
                u64 b = ft->size;
                for (int d = 0; d < r; d++) {
                    b *= st.cdims[d];
                }
                if (b <= (1u << 20)) {
                    break;
                }
                int big = 0;
                for (int d = 1; d < r; d++)
                    if (st.cdims[d] > st.cdims[big]) {
                        big = d;
                    }
                if (st.cdims[big] == 1) {
                    break;          // the elements are larger than that
                }
                st.cdims[big] = (st.cdims[big] + 1) / 2;
            }
        }
        if ((int)st.cdims.size() != r) {
            fail("chunk rank does not match dataset rank");
        }
        for (int d = 0; d < r; d++) {
            if (!st.cdims[d]) {
                fail("chunk dimensions must be positive");
            }
            if (sp.maxdims.size() > memsz(d) && sp.maxdims[d] != UNDEF && st.cdims[d] > sp.maxdims[d] && sp.maxdims[d] > 0) {
                fail("chunk dimension exceeds maximum dimension");
            }
        }
    } else if (layout == 0) {
        if (total > 60000) {
            fail("compact datasets are limited to 64 KiB");
        }
        st.inl.assign(memsz(total), 0);
    }
    // fill value in file encoding
    Bytes fill;
    if (!opt.fill.empty() && opt.filltype) {
        fill.resize(ft->size);
        Conv c;
        c.f = f;
        c.dstfile = true;
        c.run(*opt.filltype, opt.fill.data(), *ft, fill.data(), 1);
    }
    bool hasfill = false;
    for (size_t i = 0; i < fill.size(); i++) {
        hasfill |= fill[i] != 0;
    }
    std::vector<Filter> filters = opt.filters;
    u64 nelem = 1;
    for (size_t d = 0; d < st.cdims.size(); d++) {
        nelem *= st.cdims[d];
    }
    for (size_t i = 0; i < filters.size(); i++) {
        if (!(filters[i].flags & 1) && !f->jw && !filterAvail(filters[i].id)) {
            fail("filter %u (%s) is not available", filters[i].id, filterName(filters[i]));
        }
        if (!opt.rawfilters) {
            filterParams(filters[i], *ft, nelem, fill);
        }
    }
    if (f->jw) {
        filters = jdFilters(filters, *ft);
    }
    if (layout == 0 && hasfill)
        for (u64 i = 0; i < sp.npoints(); i++) {
            memcpy(&st.inl[memsz(i * ft->size)], fill.data(), ft->size);
        }
    if (layout == 1) {
        if (total && f->jw) {
            st.size = total;            // its place comes with the first write
        } else if (total) {
            st.addr = f->alloc(total);
            st.size = total;
            if (hasfill) {
                Bytes z((size_t)std::min<u64>(total / ft->size, (1u << 20) / ft->size + 1) * ft->size);
                for (size_t i = 0; i < z.size(); i += ft->size) {
                    memcpy(&z[i], fill.data(), ft->size);
                }
                for (u64 o = 0; o < total; o += z.size()) {
                    f->write(st.addr + o, z.data(), (size_t)std::min<u64>(z.size(), total - o));
                }
            }
        } else {
            st.size = 0;
        }
    }
    Wr tw;
    Bytes tb;
    u8 tfl = 1;
    if (mtype->named != UNDEF && mtype->nfile == f && !f->jw) {
        Wr w;
        w.u1(3);
        w.u1(2);
        w.addr(mtype->named);
        tb = w.b;
        tfl = 2 | 1;
        countType(f, mtype, 1);
    } else {
        encodeType(tw, *ft);
        tb = tw.b;
    }
    Shape s = sp;
    s.sel = SEL_ALL;
    if (s.maxdims.size() != s.dims.size()) {
        s.maxdims = s.dims;
    }
    Bytes sb = encodeShape(s);
    if (layout == 3 && !opt.vmaps.empty()) {
        const Bytes v = encodeVirtual(f, opt.vmaps, s);
        f->gput(v.data(), v.size(), st.addr, st.vidx);
    }
    Bytes fb = encodeFill(opt.alloct ? opt.alloct : (layout >= 2 ? 3 : 1), opt.fillt, !fill.empty(), fill, opt.nofill);
    Bytes lb = encodeLayout(st);
    Bytes pb = filters.empty() ? Bytes() : encodeFilters(filters);
    size_t need = sb.size() + tb.size() + fb.size() + lb.size() + pb.size() + 5 * 6 + 96;
    out = f->newNode(need);
    out->add(M_SPACE, sb, 0);
    out->add(M_DTYPE, tb, tfl);
    out->add(M_FILL, fb, 1);
    out->add(M_LAYOUT, lb, 0);
    if (!pb.empty()) {
        out->add(M_FILTER, pb, 0);
    }
    out->add(M_AINFO, encodeAinfo(), 0);
    orderAttrs(*out, opt.attrorder);
    DatasetP d(new Dataset(out));
    d->loaded = true;
    f->dsets[out->addr] = d;
    return d;
}

} // namespace nh5
