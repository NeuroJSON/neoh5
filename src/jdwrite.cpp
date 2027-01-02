/*
 * NeoH5 - JData documents in BJData (.pmat and similar files), written from HDF5 objects
 *
 * The objects of a document that is new or being changed are in memory, as nodes with the header
 * messages an HDF5 file would hold. A flush walks them and writes the document in one pass: text and
 * small values are put together in memory, larger arrays are copied from where they are. Arrays of
 * many megabytes went to the file when they were written, with room before them; the document is laid
 * out around them, with no-ops in between, and written to a new file when it does not fit.
 * The mapping is in docs/pmat.md.
 *
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "jdata.hpp"
#include <algorithm>

namespace nh5 {

bool jdName(const std::string& path) {
    static const char* const ends[] = {".pmat", ".jdb", ".bmmap"};
    for (const char* e : ends) {
        const size_t n = strlen(e);
        if (path.size() > n && !path.compare(path.size() - n, n, e)) {
            return true;
        }
    }
    return false;
}

} // namespace nh5

#if defined(NEOH5_NO_JDATA) || defined(NEOH5_EXTERNAL_DEFLATE)      // built without it, or without src/jdai
namespace nh5 {

static void without() {
    fail("this build of NeoH5 cannot write JData files");
}
void jdCreate(File*) {
    without();
}
void jdEdit(File*) {
    without();
}
u64 jdNewId(File*) {
    return 0;
}
u64 jdAlloc(File*, u64, bool, bool) {
    return UNDEF;
}
void jdFree(File*, u64) {}
u8* jdMem(File*, u64, u64, bool) {
    return nullptr;
}
bool jdInFile(File*, u64) {
    return false;
}
u64 jdText(File*, const u8*, size_t) {
    return 0;
}
TypeP jdStorage(const TypeP& t) {
    return t;
}
bool jdPlain(const Type&) {
    return false;
}
bool jdNumber(const Type&) {
    return false;
}
void jdCheckAttr(Node&, const Attr&) {}
std::vector<Filter> jdFilters(const std::vector<Filter>& v, const Type&) {
    return v;
}
bool jdAsIs(const Dataset&, const std::vector<u64>&) {
    return false;
}
void jdPack(const Dataset&, const std::vector<u64>&, Bytes&, Chunk&) {}
const u8* jdUnpack(const Dataset&, const Chunk&, Bytes& tmp) {
    return tmp.data();
}
u64 jdClip(const Dataset&, const std::vector<u64>&, const u8*, u8*, std::vector<u64>&) {
    return 0;
}
void jdAdopt(Dataset&) {}
void jdFlush(File*, bool) {}
void jdSpill(File*) {}

} // namespace nh5
#else
#include "jdoc.hpp"
#include <atomic>
#include <cmath>
#include <deque>
#include <limits>
#include <set>
#include <unordered_map>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
    #include <io.h>
#else
    #include <unistd.h>
#endif

namespace nh5 {

static const int kSlotBits = 24;                    // of an address in memory: the place in a slot
static const u64 kSlot = 1ull << kSlotBits;
static const u64 kOwn = LIMIT(32768, 256);                      // blocks from this size on are allocated one by one
static const u64 kInFile = LIMIT(8u << 20, 512);                // arrays from this size on go to the file at once
static const u64 kCopy = LIMIT(4096, 64);                      // smaller values are copied into the text around them
static const u64 kLimit = LIMIT(256u << 20, 2000);               // more than this in memory goes to the file

struct JWriter {
    struct Slot {
        u8* p;
        u64 n;                  // bytes from p to the end of the block
        bool own, first;        // one value's block, and its first slot
    };
    std::mutex mtx;
    std::vector<Slot> slot;
    u64 used = 0;               // bytes in blocks of their own
    u64 at = 0, end = 0;        // of the block that small values share
    u64 textat = 0, textend = 0;
    u64 blocks = 0;
    u64 nodes = 0;
    u64 newnodes = 0, newbytes = 0;     // since the last array that went to the file
    std::atomic<bool> changed;
    u64 limit = kLimit;
    /* a document that was opened for changing */
    u64 src = 0;                // its size: addresses below are places in it
    bool inmem = false;         // it is read from memory, and the file always written as a whole
    bool moved = false;         // the changed document went to another file: src still is where it was
    bool each = false;          // groups are not copied as a whole: some links name the objects in them
    bool stubs = false;         // nor are values: some are in records after the document
    std::set<u64> touched;      // the objects of it that were changed
    struct Saved {                                  // one of these that is a group, as it was: flushes write over it
        bool list = false;
        std::map<std::string, Original> was;
        std::vector<OriginalAttr> attrs;
        std::vector<Bytes> text;                    // of each attribute
    };
    std::map<u64, Saved> saved;

    JWriter() : changed(true) {}
    JWriter(const JWriter&) = delete;
    JWriter& operator=(const JWriter&) = delete;
    ~JWriter() {
        for (Slot& s : slot) {
            if (s.first) {
                free(s.p);
            }
        }
    }
    u64 block(u64 n, bool own) {                    // the caller holds mtx
        u8* p = (u8*)malloc((size_t)n);
        if (!p) {
            fail("out of memory");
        }
        const u64 a = JD_MEM + ((u64)slot.size() << kSlotBits);
        for (u64 o = 0; o < n; o += kSlot) {
            slot.push_back(Slot{p + o, n - o, own, o == 0});
        }
        used += own ? n : 0;
        return a;
    }
    u64 take(u64& a, u64& e, u64 n) {               // from a block that is shared
        if (n > e - a) {
            const u64 size = blocks++ ? 1u << 20 : 65536;
            a = block(size, false);
            e = a + size;
        }
        const u64 r = a;
        a += std::min(e - a, (n + 7) / 8 * 8);
        return r;
    }
    u8* find(u64 a, u64 n) const {
        const u64 k = (a - JD_MEM) >> kSlotBits, o = a & (kSlot - 1);
        if (k >= slot.size() || !slot[(size_t)k].p || o > slot[(size_t)k].n || n > slot[(size_t)k].n - o) {
            return nullptr;
        }
        return slot[(size_t)k].p + o;
    }
};

/* ---------------------------------------------------------------- places */
u64 jdNewId(File* f) {
    f->jw->newnodes++;
    f->jw->changed = true;
    return JD_NODE + 16 * f->jw->nodes++;
}
bool jdInFile(File* f, u64 n) {
    return n >= kInFile && !f->jw->inmem;
}
u64 jdAlloc(File* f, u64 n, bool infile, bool next) {
    JWriter& w = *f->jw;
    std::lock_guard<std::mutex> lk(w.mtx);
    w.changed = true;
    if (infile && jdInFile(f, n)) {
        // room for what the document has before this array: most likely, all that is new
        const u64 gap = next ? 0 : LIMIT(4096, 300) + w.newbytes + 64 * w.newnodes, a = (f->eof + gap + 63) / 64 * 64;
        w.newbytes = w.newnodes = 0;
        f->eof = a + n;
        return a;
    }
    w.newbytes += n;
    return n >= kOwn ? w.block(n, true) : w.take(w.at, w.end, n);
}
void jdFree(File* f, u64 a) {
    JWriter& w = *f->jw;
    if (a < JD_MEM || a == UNDEF) {
        return;
    }
    std::lock_guard<std::mutex> lk(w.mtx);
    const u64 k = (a - JD_MEM) >> kSlotBits;
    if (k < w.slot.size() && w.slot[(size_t)k].own && w.slot[(size_t)k].first) {
        const u64 n = w.slot[(size_t)k].n;
        free(w.slot[(size_t)k].p);
        for (u64 i = 0; i * kSlot < n; i++) {
            w.slot[(size_t)(k + i)] = JWriter::Slot{nullptr, 0, false, false};
        }
        w.used -= n;
    }
}
u8* jdMem(File* f, u64 a, u64 n, bool change) {
    JWriter& w = *f->jw;
    if (a < JD_MEM) {
        if (change && (w.moved || w.inmem)) {
            w.changed = true;
        }
        return w.inmem && a <= w.src && n <= w.src - a ? const_cast<u8*>(f->jd->p) + a : nullptr;
    }
    if (a & kHeap) {
        return nullptr;
    }
    if (change) {
        w.changed = true;
    }
    std::lock_guard<std::mutex> lk(w.mtx);
    return w.find(a, n);
}
u64 jdText(File* f, const u8* p, size_t n) {
    JWriter& w = *f->jw;
    std::lock_guard<std::mutex> lk(w.mtx);
    if (n >= kOwn) {
        const u64 a = w.block(n, false);
        memcpy(w.find(a, n), p, n);
        return a;
    }
    const u64 a = w.take(w.textat, w.textend, n);
    if (n) {
        memcpy(w.find(a, n), p, n);
    }
    return a;
}

/* ---------------------------------------------------------------- types */
enum Kind { K_NUM, K_BOOL, K_CPX, K_CHARS, K_TEXT, K_ENUM, K_REC, K_SEQ, K_ARR };

static bool isPair(const Type& t) {
    return t.cls == T_COMPLEX || (t.cls == T_COMPOUND && t.fields.size() == 2 && t.fields[0].name == "r" && t.fields[1].name == "i"
                                  && t.fields[0].type->cls == T_FLOAT && same(*t.fields[0].type, *t.fields[1].type)
                                  && t.fields[0].off == 0 && t.fields[1].off == t.fields[0].type->size && t.size == 2 * t.fields[0].type->size);
}
static Kind kindOf(const Type& t) {
    switch (t.cls) {
        case T_STRING:
            return t.vstr ? K_TEXT : K_CHARS;
        case T_ENUM: {
            if (t.fields.size() == 2 && t.size == 1 && t.fields[0].name == "FALSE" && t.fields[1].name == "TRUE" && t.evals[0][0] == 0
                    && t.evals[1][0] == 1) {
                return K_BOOL;
            }
            return K_ENUM;
        }
        case T_COMPLEX:
            return K_CPX;
        case T_COMPOUND:
            return isPair(t) ? K_CPX : K_REC;
        case T_VLEN:
            return K_SEQ;
        case T_ARRAY:
            return K_ARR;
        default:
            return K_NUM;
    }
}
static char markOf(const Type& t) {                 // of a number
    if (t.cls == T_FLOAT) {
        return t.size == 2 ? 'h' : t.size == 4 ? 'd' : 'D';
    }
    switch (t.size) {
        case 1:
            return t.sign ? 'i' : 'U';
        case 2:
            return t.sign ? 'I' : 'u';
        case 4:
            return t.sign ? 'l' : 'm';
        default:
            return t.sign ? 'L' : 'M';
    }
}
static const char* nameOf(const Type& t) {          // _ArrayType_
    switch (markOf(t)) {
        case 'h':
            return "half";
        case 'd':
            return "single";
        case 'D':
            return "double";
        case 'i':
            return "int8";
        case 'U':
            return "uint8";
        case 'I':
            return "int16";
        case 'u':
            return "uint16";
        case 'l':
            return "int32";
        case 'm':
            return "uint32";
        case 'L':
            return "int64";
        default:
            return "uint64";
    }
}
static const Type& partOf(const Type& t) {          // of a complex number
    return t.cls == T_COMPLEX ? *t.base : *t.fields[0].type;
}
/* the numbers a tile is made of */
static size_t elemOf(const Type& t) {
    return kindOf(t) == K_CPX ? partOf(t).size : t.size;
}

TypeP jdStorage(const TypeP& t0) {
    const Type& t = *t0;
    switch (t.cls) {
        case T_INT:
            if (t.size == 1 || t.size == 2 || t.size == 4 || t.size == 8) {
                return mkint((int)t.size, t.sign);
            }
            break;
        case T_FLOAT:
            if (t.size == 2 || t.size == 4 || t.size == 8) {
                TypeP s = mkfloat((int)t.size);
                TypeP b = mkfloat((int)t.size, true);
                if (same(t, *s) || same(t, *b)) {
                    return s;
                }
            }
            break;
        case T_STRING:
            return t0;
        case T_ENUM: {
            TypeP e(new Type(t));
            e->base = jdStorage(t.base);
            e->named = UNDEF;
            e->be = false;
            if (t.base->be) {
                for (Bytes& v : e->evals) {
                    std::reverse(v.begin(), v.end());
                }
            }
            if (!e->fields.empty() && t.base->cls == T_INT) {
                return e;
            }
            break;
        }
        case T_COMPOUND: {
            TypeP r(new Type(t));
            r->named = UNDEF;
            for (Field& d : r->fields) {
                d.type = jdStorage(d.type);
                const Kind k = kindOf(*d.type);
                if (k == K_SEQ) {
                    fail("a JData file cannot hold records with lists of their own length");
                }
            }
            return r;
        }
        case T_COMPLEX: {
            TypeP c(new Type(t));
            c->base = jdStorage(t.base);
            c->named = UNDEF;
            c->be = false;
            return c;
        }
        case T_ARRAY: {
            TypeP a(new Type(t));
            a->base = jdStorage(t.base);
            a->named = UNDEF;
            if (kindOf(*a->base) != K_SEQ) {
                return a;
            }
            break;
        }
        case T_VLEN: {
            if (t.base->cls != T_INT && t.base->cls != T_FLOAT) {
                break;
            }
            TypeP v(new Type(t));
            v->base = jdStorage(t.base);
            v->named = UNDEF;
            return v;
        }
        default:
            break;
    }
    fail("a JData file cannot hold values of the type %s", t.desc().c_str());
}
static bool plainRecord(const Type& t) {            // in memory as in the file
    size_t at = 0;
    for (const Field& d : t.fields) {
        const Kind k = kindOf(*d.type);
        if (d.off != at || !(k == K_NUM || k == K_CHARS || k == K_CPX || k == K_ENUM || (k == K_REC && plainRecord(*d.type)))) {
            return false;
        }
        at += d.type->size;
    }
    return at == t.size;
}
bool jdNumber(const Type& t) {
    return kindOf(t) == K_NUM;
}
bool jdPlain(const Type& t) {
    const Kind k = kindOf(t);
    return k == K_NUM || k == K_BOOL || k == K_CPX || k == K_CHARS || (k == K_REC && plainRecord(t));
}
void jdCheckAttr(Node& o, const Attr& a) {
    jdStorage(a.type);
    if (o.kind() == N_TYPE) {
        fail("a JData file cannot hold named types");
    }
    if (kindOf(*a.type) == K_SEQ && a.shape.rank() != 1) {
        fail("a JData file holds lists of their own length in one dimension only");
    }
    if (o.kind() == N_DATASET) {
        DatasetP d = datasetOf(o.f, o.f->node(o.addr));
        if (kindOf(*d->ftype) == K_SEQ) {
            fail("in a JData file, lists of their own length cannot have attributes");
        }
    }
    o.f->jw->newbytes += a.name.size() + a.data.size() + 64;
}

/* ---------------------------------------------------------------- chunks */
/* whatever compresses in HDF5 is zstd here, after a shuffle: smaller and faster than deflate */
std::vector<Filter> jdFilters(const std::vector<Filter>& v, const Type& t) {
    std::vector<Filter> o;
    for (const Filter& f : v) {
        if (f.id == 2 || f.id == 3) {               // shuffle, checksum
            continue;
        }
        u32 level = 3;
        if (f.id == 1 && !f.cd.empty()) {
            level = f.cd[0] <= 6 ? 3 : f.cd[0] <= 8 ? 6 : 9;
        } else if (f.id == 32015 && !f.cd.empty()) {
            level = std::min<u32>(19, std::max<u32>(1, f.cd[0]));
        }
        Filter s, z;
        s.id = 2;
        s.flags = z.flags = 0;
        s.name = "shuffle";
        s.cd.push_back((u32)elemOf(t));
        z.id = 32015;
        z.name = "zstd";
        z.cd.push_back(level);
        if (elemOf(t) > 1) {
            o.push_back(s);
        }
        o.push_back(z);
        break;
    }
    return o;
}

static std::vector<u64> extentAt(const Dataset& d, const std::vector<u64>& sc) {
    std::vector<u64> e(sc.size());
    for (size_t i = 0; i < sc.size(); i++) {
        const u64 lo = sc[i] * d.st.cdims[i];
        e[i] = std::min(d.st.cdims[i], d.space.dims[i] > lo ? d.space.dims[i] - lo : 0);
    }
    return e;
}
u64 jdClip(const Dataset& d, const std::vector<u64>& sc, const u8* full, u8* out, std::vector<u64>& ext) {
    const size_t fs = d.ftype->size;
    ext = extentAt(d, sc);
    copyBox(full, strides(d.st.cdims, false), out, strides(ext, false), ext, fs);
    return numel(ext) * fs;
}

bool jdAsIs(const Dataset& d, const std::vector<u64>& sc) {
    return d.filters.empty() && elemOf(*d.ftype) > 1 && kindOf(*d.ftype) != K_CPX && extentAt(d, sc) == d.st.cdims;
}
void jdPack(const Dataset& d, const std::vector<u64>& sc, Bytes& raw, Chunk& c) {
    const Type& t = *d.ftype;
    const size_t es = elemOf(t);
    c.ext.clear();
    if (extentAt(d, sc) != d.st.cdims) {
        Bytes cut(raw.size());
        cut.resize((size_t)jdClip(d, sc, raw.data(), cut.data(), c.ext));
        raw.swap(cut);
    }
    if (kindOf(t) == K_CPX) {                       // all real parts, then all imaginary ones
        Bytes p(raw.size());
        const u64 n = raw.size() / (2 * es);
        moveRun(raw.data(), 2 * es, p.data(), es, n, es);
        moveRun(raw.data() + es, 2 * es, p.data() + n * es, es, n, es);
        raw.swap(p);
    }
    c.mask = 1;
    if (d.filters.empty() && es > 1) {
        return;
    }
    const Filter* z = d.filters.empty() ? nullptr : &d.filters.back();
    const bool shuffle = !d.filters.empty() && d.filters[0].id == 2;
    Bytes s;
    const u8* p = raw.data();
    if (shuffle) {
        s.resize(raw.size());
        codec::shuffle_bytes(p, s.data(), raw.size() / es, es);
        p = s.data();
    }
    Bytes o;
    if (z && z->id == 1) {
        codec::ParallelOptions po;
        po.level = z->cd.empty() ? 6 : (int)z->cd[0];
        po.nthread = 1;
        o = codec::zlib_compress(p, raw.size(), po);
    } else {
        o = codec::zstd_compress(p, raw.size(), z && !z->cd.empty() ? (int)z->cd[0] : 1, shuffle ? raw.size() / es : 0);
    }
    if (es > 1 && o.size() >= raw.size()) {
        return;                                     // it did not get smaller
    }
    c.mask = 0;
    raw.swap(o);
}

const u8* jdUnpack(const Dataset& d, const Chunk& c, Bytes& tmp) {
    const Type& t = *d.ftype;
    const size_t fs = t.size, es = elemOf(t);
    const u64 full = d.chunkBytes(), n = c.ext.empty() ? full : numel(c.ext) * fs;
    const bool pairs = kindOf(t) == K_CPX;
    Bytes raw, part;
    const u8* p = d.node->f->view(c.addr, (size_t)c.size, raw);
    if (c.mask) {
        if (c.size != n) {
            fail("a chunk has the wrong size");
        }
        if (c.ext.empty() && !pairs && raw.empty()) {
            return p;
        }
    } else {
        Bytes& o = c.ext.empty() && !pairs ? tmp : part;
        o.resize((size_t)n);
        bool ok = false;
        const size_t sh = !d.filters.empty() && d.filters[0].id == 2 && !d.filters[0].cd.empty() ? d.filters[0].cd[0] : 1;
        try {
            ok = !d.filters.empty() && d.filters.back().id == 1 ? codec::zlib_decompress_into(p, (size_t)c.size, o.data(), (size_t)n, sh)
                 : codec::zstd_decompress_into(p, (size_t)c.size, o.data(), (size_t)n, sh);
        } catch (std::exception& e) {
            fail("damaged compressed data: %s", e.what());
        }
        if (!ok) {
            fail("compressed data with too few bytes");
        }
        p = o.data();
    }
    if (pairs) {
        Bytes j((size_t)n);
        const u64 k = n / (2 * es);
        moveRun(p, es, j.data(), 2 * es, k, es);
        moveRun(p + k * es, es, j.data() + es, 2 * es, k, es);
        part.swap(j);
        p = part.data();
    }
    if (c.ext.empty()) {
        if (p == tmp.data()) {
            return p;
        }
        tmp.assign(p, p + n);
        return tmp.data();
    }
    tmp.assign((size_t)full, 0);
    if (!d.fill.empty()) {
        for (u64 i = 0; i < full; i += fs) {
            memcpy(&tmp[(size_t)i], d.fill.data(), fs);
        }
    }
    copyBox(p, strides(c.ext, false), tmp.data(), strides(d.st.cdims, false), c.ext, fs);
    return tmp.data();
}

/* ---------------------------------------------------------------- arrays of the document */
/* an object's attributes refer to texts in the document, whose place may be written over */
static void ownAttrs(Node& n) {
    File* f = n.f;
    for (Msg& m : n.msgs) {
        if (m.type != M_ATTR) {
            continue;
        }
        Attr a = decodeAttr(m.data, f);
        if (!a.type->hasvlen() || !a.shape.cls) {
            continue;
        }
        const TypeP t = memLayout(a.type);
        const size_t k = (size_t)a.shape.npoints();
        Bytes x(k * t->size, 0);
        Conv r, w;
        r.f = w.f = f;
        r.srcfile = w.dstfile = true;
        r.run(*a.type, a.data.data(), *t, x.data(), k);
        w.run(*t, x.data(), *a.type, a.data.data(), k);
        reclaim(*t, x.data(), k);
        m.data = encodeAttr(a);
    }
}
static void refreshed(Dataset& d) {                 // the messages that describe an array
    Node& n = *d.node;
    for (u16 m : {M_SPACE, M_DTYPE, M_FILL, M_LAYOUT, M_FILTER}) {
        n.drop(m);
    }
    describe(d);
    n.dirty = true;
}

void jdAdopt(Dataset& d) {
    File* f = d.node->f;
    const std::shared_ptr<JArray> a = d.node->jd;
    if (!a) {
        return;
    }
    ownAttrs(*d.node);
    const TypeP t = jdStorage(a->type);
    bool grows = false;
    for (size_t i = 0; i < a->space.dims.size(); i++) {
        grows |= i < a->space.maxdims.size() && a->space.maxdims[i] != a->space.dims[i];
    }
    // what was decoded has zeros where a chunk reaches past the array, not its fill value
    for (auto it = d.cache.begin(); it != d.cache.end();) {
        const std::vector<u64> sc = (it++)->first;
        d.dropChunk(sc);
    }
    const bool vl = t->hasvlen();
    Store st;
    st.esize = (u32)t->size;
    std::map<std::vector<u64>, Chunk> table;
    if (a->native) {
        std::map<std::vector<u64>, Chunk> c;
        a->places(c);
        st.cls = 2;
        st.cdims = a->cdims;
        bool odd = false;                           // one value for a whole chunk
        for (auto it = c.begin(); it != c.end(); ++it) {
            odd |= it->second.mask > 1;
        }
        if (!odd) {
            table.swap(c);
            Dataset& o = d;
            o.st = st;
            for (auto it = table.begin(); it != table.end(); ++it) {
                std::vector<u64> e = extentAt(o, it->first);
                if (e != st.cdims) {
                    it->second.ext = e;
                }
            }
            o.chunks.swap(table);
            o.loaded = true;
            o.ftype = t;
            d.node->jd.reset();
            refreshed(d);
            return;
        }
    }
    if (!vl && a->addr != UNDEF && !grows && a->stored >= kCopy) {
        st.cls = 1;                                 // stays where it is
        st.addr = a->addr;
        st.size = a->stored;
        d.st = st;
        d.ftype = t;
        d.node->jd.reset();
        refreshed(d);
        return;
    }
    Bytes v = jdAll(f, *a);
    if (!same(*a->type, *t) && !vl) {
        v = converted(*a->type, v.data(), *t, v.size() / a->type->size);
    }
    if (vl) {                                       // the texts stay when the document moves
        const TypeP m = memLayout(a->type);
        const u64 n = v.size() / a->type->size;
        Bytes x((size_t)(n * m->size), 0), y((size_t)(n * t->size), 0);
        Conv r, w;
        r.f = w.f = f;
        r.srcfile = w.dstfile = true;
        r.run(*a->type, v.data(), *m, x.data(), (size_t)n);
        w.run(*m, x.data(), *t, y.data(), (size_t)n);
        reclaim(*m, x.data(), (size_t)n);
        v.swap(y);
    }
    d.ftype = t;
    d.node->jd.reset();
    d.chunks.clear();
    d.loaded = true;
    if (!grows && !a->chunked) {
        st.cls = 1;
        st.size = v.size();
        if (!v.empty()) {
            st.addr = jdAlloc(f, v.size());
            f->write(st.addr, v.data(), v.size());
        }
        d.st = st;
        d.filters.clear();
        refreshed(d);
        return;
    }
    st.cls = 2;
    st.cdims = a->cdims;
    if (!a->chunked) {                              // an array that can grow, of a kind without tiles
        st.cdims = d.space.dims;
        for (u64& x : st.cdims) {
            x = std::max<u64>(1, x);
        }
        u64 row = t->size;
        for (size_t i = 1; i < st.cdims.size(); i++) {
            row *= st.cdims[i];
        }
        st.cdims[0] = std::max<u64>(1, 65536 / row);
    }
    d.st = st;
    d.filters = jdFilters(d.filters, *t);
    refreshed(d);
    std::vector<u64> grid(st.cdims.size()), sc(st.cdims.size(), 0);
    for (size_t i = 0; i < grid.size(); i++) {
        grid[i] = (d.space.dims[i] + st.cdims[i] - 1) / st.cdims[i];
    }
    std::mutex m;
    const std::vector<u64> all = strides(d.space.dims, false), in = strides(st.cdims, false);
    for (u64 left = numel(grid); left > 0; left--) {
        Bytes b((size_t)d.chunkBytes(), 0);
        u64 from = 0;
        for (size_t i = 0; i < sc.size(); i++) {
            from += sc[i] * st.cdims[i] * all[i];
        }
        copyBox(v.data() + from * t->size, all, b.data(), in, extentAt(d, sc), t->size);
        d.storeChunk(sc, b, m);
        for (size_t i = sc.size(); i-- > 0;) {
            if (++sc[i] < grid[i]) {
                break;
            }
            sc[i] = 0;
        }
    }
}

/* ---------------------------------------------------------------- the document, written */
static std::string keyName(const std::string& s) {  // the reverse of linkName
    if (s == "%") {
        return "";
    }
    if (s == "%2E") {
        return ".";
    }
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (!s.compare(i, 3, "%2F")) {
            o += '/';
            i += 2;
        } else {
            o += s[i];
        }
    }
    return o;
}

enum { S_TEXT, S_PAD, S_MEM, S_FILE };
struct Seg {                                        // a piece of the document
    int kind;
    u64 at;                     // S_TEXT: in the text; S_FILE: in the file
    const u8* p;                // S_MEM
    u64 n;                      // S_PAD: no-ops, as many as the layout needs
    u64* slot;                  // what holds the address of these bytes: it changes when they move
    u64 pos;                    // in the new document
};
struct Mark {                                       // a place in the document, before it is laid out
    size_t seg;
    u64 off;
};
struct Patch {                                      // a number in the text: to - from + add
    Mark at, to, from;
    int w;
    i64 add;
};
struct Src {                                        // an array's bytes
    const u8* p;                // null: in the file
    u64 at, n;
    u64* slot;
};

struct Emit {
    File* f;
    JWriter& w;
    const bool closing;
    Bytes text;
    size_t from = 0;            // the text from here on is not in a piece yet
    std::vector<Seg> seg;
    std::deque<Bytes> own;      // values made for the document
    std::vector<Patch> patch;
    std::unordered_map<u64, std::string> first;     // objects with several names: the path of the first
    struct Top {
        std::string path;
        Mark b, e;
    };
    std::vector<Top> top;       // the members of the root
    bool strays = false;        // values that were not changed, but moved
    Emit(File* f_, bool c) : f(f_), w(*f_->jw), closing(c) {
        text.reserve(65536);
    }

    /* ---- pieces ---- */
    void b(int c) {
        text.push_back((u8)c);
    }
    void raw(const void* p, size_t n) {
        text.insert(text.end(), (const u8*)p, (const u8*)p + n);
    }
    void le(u64 v, int n) {
        u8 t[8];
        putle(t, v, n);
        raw(t, n);
    }
    static char intMark(u64 v) {
        return v <= 255 ? 'U' : v <= 65535 ? 'u' : v <= 0xffffffffull ? 'm' : 'M';
    }
    void num(u64 v) {
        const char m = intMark(v);
        b(m);
        le(v, width(m));
    }
    void key(const char* s, size_t n) {
        num(n);
        raw(s, n);
    }
    void key(const std::string& s) {
        key(s.data(), s.size());
    }
    void str(const void* p, size_t n) {
        b('S');
        num(n);
        raw(p, n);
    }
    void str(const std::string& s) {
        str(s.data(), s.size());
    }
    void cut() {
        if (text.size() > from) {
            seg.push_back(Seg{S_TEXT, from, nullptr, text.size() - from, nullptr, 0});
            from = text.size();
        }
    }
    void pad() {                                    // no-ops may come here
        cut();
        seg.push_back(Seg{S_PAD, 0, nullptr, 0, nullptr, 0});
    }
    Mark mark() const {
        return Mark{seg.size(), text.size() - from};
    }
    void bytes(const Src& s) {
        if (s.p && s.n < kCopy) {
            raw(s.p, (size_t)s.n);
            return;
        }
        cut();
        seg.push_back(Seg{s.p ? S_MEM : S_FILE, s.at, s.p, s.n, s.slot, 0});
    }
    Src made(Bytes& v) {
        own.push_back(Bytes());
        own.back().swap(v);
        return Src{own.back().data(), 0, own.back().size(), nullptr};
    }
    /* [$type#dimensions: what follows are the elements. pairs: of complex numbers */
    void head(char m, const std::vector<u64>& d, bool pairs = false) {
        b('[');
        b('$');
        b(m);
        sizes(d, pairs);
    }
    void sizes(const std::vector<u64>& d, bool pairs = false) {
        b('#');
        if (d.size() == 1) {
            num(d[0]);
        } else {
            if (pairs) {
                b('[');
            }
            list(d);
            if (pairs) {
                b(']');
            }
        }
    }
    void list(const std::vector<u64>& d, char m = 0) {
        u64 most = 0;
        for (u64 x : d) {
            most = std::max(most, x);
        }
        m = m ? m : intMark(most);
        b('[');
        b('$');
        b(m);
        b('#');
        num(d.size());
        for (u64 x : d) {
            le(x, width(m));
        }
    }

    /* ---- values ---- */
    struct Info {                                   // the members of _DataInfo_
        std::vector<Attr> attrs;
        Bytes set;              // settings, as they are written
        Bytes kept;             // members as they were in the document
        bool any() const {
            return !attrs.empty() || !set.empty() || !kept.empty();
        }
    };
    /* settings are written like text, and then taken from it */
    template<class F> static void setting(Info& i, File* f, const char* k, F fn) {
        Emit e(f, false);
        e.key(k, strlen(k));
        fn(e);
        i.set.insert(i.set.end(), e.text.begin(), e.text.end());
    }
    void info(const Info& i) {
        if (!i.any()) {
            return;
        }
        key("_DataInfo_", 10);
        b('{');
        raw(i.kept.data(), i.kept.size());
        for (const Attr& a : i.attrs) {
            key(a.name);
            attr(a);
        }
        raw(i.set.data(), i.set.size());
        b('}');
    }
    void attr(const Attr& a) {
        const TypeP t = jdStorage(a.type);
        const size_t n = (size_t)a.shape.npoints();
        if (a.shape.cls && a.data.size() < n * a.type->size) {
            fail("attribute '%s' has too few bytes", a.name.c_str());
        }
        if (same(*t, *a.type)) {
            Bytes v(a.data.begin(), a.data.end());
            array(*t, a.shape, made(v), Info());
            return;
        }
        Bytes v(n * t->size, 0);
        Conv c;
        c.f = f;
        c.srcfile = c.dstfile = true;
        c.run(*a.type, a.data.data(), *t, v.data(), n);
        array(*t, a.shape, made(v), Info());
    }
    const u8* heap(const u8* id, u64& n, File::HeapRef& r) {     // an element of variable length
        const u64 col = getle(id + 4, 8);
        n = getle(id + 12, 4);
        if (!n || !getle(id, 4)) {
            n = 0;
            return id;
        }
        if (col >= JD_MEM && !(col & kHeap)) {
            const u8* p = w.find(col, n);
            if (!p) {
                fail("text not found");
            }
            return p;
        }
        r = File::HeapRef();
        f->gref(col, (u32)n, r);
        return r.p;
    }
    void annotation(const char* type, const std::vector<u64>& size, bool scalar, const Info& i) {
        b('{');
        info(i);
        key("_ArrayType_", 11);
        str(type, strlen(type));
        key("_ArraySize_", 11);
        if (scalar) {
            num(1);
        } else {
            list(size);
        }
    }
    void data(const Src& s, char m, const std::vector<u64>& d, bool pairs = false) {
        if (!s.p) {
            pad();
        }
        key("_ArrayData_", 11);
        head(m, d, pairs);
        bytes(s);
    }

    void array(const Type& t, const Shape& s, const Src& v, const Info& i0) {
        const Kind k = kindOf(t);
        const bool scalar = s.cls == 1;
        const u64 n = s.cls ? s.npoints() : 0;
        const std::vector<u64> flat(1, n);
        if (!s.cls) {                               // nothing, which is not the same as no elements
            if (!i0.any()) {
                b('Z');
                return;
            }
            annotation("double", flat, false, i0);
            data(v, 'D', flat);
            b('}');
            return;
        }
        switch (k) {
            case K_NUM:
                if (i0.any()) {
                    annotation(nameOf(t), s.dims, scalar, i0);
                    data(v, markOf(t), flat);
                    b('}');
                } else {
                    if (scalar) {
                        b(markOf(t));
                    } else {
                        head(markOf(t), s.dims);
                    }
                    bytes(v);
                }
                return;
            case K_BOOL:
                if (scalar && !i0.any()) {
                    b(v.p[0] ? 'T' : 'F');
                    return;
                }
                annotation("logical", s.dims, scalar, i0);
                data(v, 'U', flat);
                b('}');
                return;
            case K_CPX:
                annotation(nameOf(partOf(t)), s.dims, scalar, i0);
                key("_ArrayIsComplex_", 16);
                b('T');
                data(v, markOf(partOf(t)), std::vector<u64> {2, n}, true);
                b('}');
                return;
            case K_CHARS: {
                if (scalar && !i0.any()) {
                    head('C', std::vector<u64>(1, t.size));
                    bytes(v);
                    return;
                }
                Info i = i0;
                if (!scalar && (n == 1 || s.dims.size() != 1)) {      // programs expect rows of characters
                    setting(i, f, ":shape", [&](Emit & e) {
                        e.list(s.dims);
                    });
                }
                const std::vector<u64> d = {n, t.size};
                annotation("char", d, false, i);
                data(v, 'U', std::vector<u64>(1, n * t.size));
                b('}');
                return;
            }
            case K_TEXT:
                texts(s, v, i0);
                return;
            case K_ENUM:
                codes(t, s, v, i0);
                return;
            case K_REC:
                records(t, s, v, i0);
                return;
            case K_SEQ: {
                File::HeapRef r;
                b('[');
                for (u64 j = 0; j < n; j++) {
                    u64 k2;
                    const u8* p = heap(v.p + 16 * j, k2, r);
                    head(markOf(*t.base), std::vector<u64>(1, k2 / t.base->size));
                    raw(p, (size_t)k2);
                }
                b(']');
                return;
            }
            case K_ARR: {                           // its dimensions follow those of the array
                Shape q = s;
                q.cls = 2;
                q.dims.insert(q.dims.end(), t.adims.begin(), t.adims.end());
                array(*t.base, q, v, i0);
                return;
            }
        }
    }
    void texts(const Shape& s, const Src& v, const Info& i0) {
        const u64 n = s.npoints();
        File::HeapRef r;
        u64 k;
        if (s.cls == 1) {
            const u8* p = heap(v.p, k, r);
            if (!i0.any()) {
                str(p, (size_t)k);
                return;
            }
            Info i = i0;
            setting(i, f, ":type", [](Emit & e) {
                e.str("string", 6);
            });
            annotation("char", std::vector<u64> {1, k}, false, i);
            data(Src{p, 0, k, nullptr}, 'U', std::vector<u64>(1, k));
            b('}');
            return;
        }
        if (s.dims.size() == 1 && n && !i0.any()) {
            b('[');
            size_t at = text.size();
            for (u64 j = 0; j < n; j++) {
                const u8* p = heap(v.p + 16 * j, k, r);
                if (text.size() - at < k + 10) {
                    text.resize(at + (size_t)k + 10 + std::max<size_t>(65536, at / 2));
                }
                u8* q = &text[at];
                const char m = intMark(k);
                q[0] = 'S';
                q[1] = (u8)m;
                putle(q + 2, k, width(m));
                memcpy(q + 2 + width(m), p, (size_t)k);
                at += 2 + width(m) + (size_t)k;
            }
            text.resize(at);
            b(']');
            return;
        }
        // the distinct texts, and the number of each element's among them
        Info i = i0;
        setting(i, f, ":type", [](Emit & e) {
            e.str("string", 6);
        });
        std::unordered_map<std::string, u32> seen;
        std::vector<u32> code((size_t)n);
        b('{');
        info(i);
        key("_EnumKey_", 9);
        b('[');
        for (u64 j = 0; j < n; j++) {
            const u8* p = heap(v.p + 16 * j, k, r);
            const auto at = seen.insert(std::make_pair(std::string((const char*)p, (size_t)k), (u32)seen.size() + 1));
            if (at.second) {
                str(p, (size_t)k);
            }
            code[(size_t)j] = at.first->second;
        }
        b(']');
        key("_EnumValue_", 11);
        const char m = intMark(seen.size());
        Bytes c((size_t)(n * width(m)));
        for (u64 j = 0; j < n; j++) {
            putle(&c[(size_t)(j * width(m))], code[(size_t)j], width(m));
        }
        head(m, s.dims);
        bytes(made(c));
        b('}');
    }
    void codes(const Type& t, const Shape& s, const Src& v, const Info& i0) {
        const size_t n = t.fields.size(), es = t.size;
        const u64 k = s.npoints();
        Info i = i0;
        bool plain = true;
        std::map<Bytes, u64> at;
        for (size_t j = 0; j < n; j++) {
            plain = plain && getle(t.evals[j].data(), (int)es) == j + 1;
            at[t.evals[j]] = j + 1;
        }
        char m = markOf(*t.base);
        Src c = v;
        if (!plain) {
            setting(i, f, ":enumCodes", [&](Emit & e) {
                e.head(m, std::vector<u64>(1, n));
                for (const Bytes& x : t.evals) {
                    e.raw(x.data(), es);
                }
            });
            m = intMark(n);
            Bytes o((size_t)(k * width(m)));
            for (u64 j = 0; j < k; j++) {
                const auto it = at.find(Bytes(v.p + j * es, v.p + (j + 1) * es));
                putle(&o[(size_t)(j * width(m))], it == at.end() ? 0 : it->second, width(m));
            }
            c = made(o);
        }
        b('{');
        info(i);
        key("_EnumKey_", 9);
        b('[');
        for (const Field& d : t.fields) {
            str(d.name);
        }
        b(']');
        if (!c.p) {
            pad();
        }
        key("_EnumValue_", 11);
        if (s.cls == 1) {
            b(m);
        } else {
            head(m, s.dims);
        }
        bytes(c);
        b('}');
    }

    /* ---- records ---- */
    struct Move {
        size_t from, to, n;
        int how;                // 0 as it is, 1 a truth value, 2 a text
    };
    void schema(const Type& t, size_t at, size_t& to, std::vector<Move>& v) {
        b('{');
        for (const Field& d : t.fields) {
            key(keyName(d.name));
            spec(*d.type, at + d.off, to, v);
        }
        b('}');
    }
    void spec(const Type& t, size_t at, size_t& to, std::vector<Move>& v) {
        size_t n = t.size;
        int how = 0;
        switch (kindOf(t)) {
            case K_NUM:
                b(markOf(t));
                break;
            case K_ENUM:
                b(markOf(*t.base));
                break;
            case K_BOOL:
                b('T');
                how = 1;
                break;
            case K_CHARS:
                b('S');
                num(t.size);
                break;
            case K_TEXT:
                raw("[$m]", 4);
                how = 2;
                n = 4;
                break;
            case K_CPX: {
                const Type& p = partOf(t);
                b('{');
                for (const char* c : {"r", "i"}) {
                    key(c, 1);
                    b(markOf(p));
                }
                b('}');
                break;
            }
            case K_REC:
                schema(t, at, to, v);
                return;
            case K_ARR: {
                size_t left = t.adims.empty() ? 1 : (size_t)t.adims[0];
                Type in(t);
                if (t.adims.size() > 1) {
                    in.adims.erase(in.adims.begin());
                    in.size = t.size / std::max<size_t>(1, left);
                }
                const Type& e = t.adims.size() > 1 ? in : *t.base;
                b('[');
                for (size_t j = 0; j < left; j++) {
                    spec(e, at + j * e.size, to, v);
                }
                b(']');
                return;
            }
            default:
                fail("a JData file cannot hold such records");
        }
        if (how == 0 && !v.empty() && v.back().how == 0 && v.back().from + v.back().n == at && v.back().to + v.back().n == to) {
            v.back().n += n;
        } else {
            v.push_back(Move{at, to, n, how});
        }
        to += n;
    }
    void records(const Type& t, const Shape& s, const Src& v, const Info& i0) {
        const u64 n = s.npoints();
        const bool table = s.cls == 1 || i0.any();
        if (table) {
            Info i = i0;
            if (s.cls == 1) {
                setting(i, f, ":shape", [](Emit & e) {
                    e.list(std::vector<u64>());
                });
            }
            b('{');
            info(i);
            key("_TableCols_", 11);
            b('[');
            for (const Field& d : t.fields) {
                str(d.name);
            }
            b(']');
            key("_TableRows_", 11);
            b('[');
            b(']');
            if (!v.p) {
                pad();
            }
            key("_TableRecords_", 14);
        }
        std::vector<Move> mv;
        size_t size = 0;
        b('[');
        b('$');
        schema(t, 0, size, mv);
        sizes(s.cls == 1 ? std::vector<u64>(1, 1) : s.dims);
        if (mv.size() == 1 && !mv[0].how && size == t.size) {
            bytes(v);
        } else {
            Bytes o((size_t)(n * size));
            std::vector<Bytes> tail;
            File::HeapRef r;
            for (const Move& m : mv) {
                if (m.how == 0) {
                    moveRun(v.p + m.from, t.size, o.data() + m.to, size, n, m.n);
                } else if (m.how == 1) {
                    for (u64 j = 0; j < n; j++) {
                        o[(size_t)(j * size + m.to)] = v.p[j * t.size + m.from] ? 'T' : 'F';
                    }
                } else {
                    Bytes at, tx;
                    for (u64 j = 0; j < n; j++) {
                        u64 k;
                        const u8* p = heap(v.p + j * t.size + m.from, k, r);
                        putle(&o[(size_t)(j * size + m.to)], j, 4);
                        at.resize(at.size() + 4);
                        putle(&at[at.size() - 4], tx.size(), 4);
                        tx.insert(tx.end(), p, p + k);
                    }
                    if (tx.size() > 0xffffffffull || n > 0xffffffffull) {
                        fail("the texts of one member are larger than 4 GiB");
                    }
                    at.resize(at.size() + 4);
                    putle(&at[at.size() - 4], tx.size(), 4);
                    at.insert(at.end(), tx.begin(), tx.end());
                    tail.push_back(Bytes());
                    tail.back().swap(at);
                }
            }
            bytes(made(o));
            for (Bytes& x : tail) {
                bytes(made(x));
            }
        }
        if (table) {
            b('}');
        }
    }

    /* ---- datasets ---- */
    Src memory(u64* slot, u64 n) {
        if (*slot >= JD_MEM) {
            const u8* p = w.find(*slot, n);
            if (!p) {
                fail("an array lost its place");
            }
            return Src{p, 0, n, slot};
        }
        if (w.inmem) {
            return Src{f->jd->p +* slot, 0, n, nullptr};
        }
        return Src{nullptr, *slot, n, slot};
    }
    void blank(const Dataset& d, Bytes& v) {
        if (!d.fill.empty()) {
            for (size_t i = 0; i < v.size(); i += d.fill.size()) {
                memcpy(&v[i], d.fill.data(), d.fill.size());
            }
        }
    }
    void dataset(Dataset& d) {
        if (d.node->jd) {
            const u64 a = d.node->addr - 1, e = jdEnd(f, d.node->addr);
            if (!w.stubs && untouched(a, e)) {      // as it is, under another name or after others
                strays = true;
                own.push_back(Bytes(f->jd->p + a, f->jd->p + e));
                bytes(Src{own.back().data(), 0, e - a, nullptr});
                return;
            }
            jdAdopt(d);
        }
        Info i;
        i.attrs = listAttrs(*d.node);
        const Type& t = *d.ftype;
        const Kind k = kindOf(t);
        const size_t r = d.space.dims.size();
        bool grows = false;
        for (size_t j = 0; j < r && j < d.space.maxdims.size(); j++) {
            grows |= d.space.maxdims[j] != d.space.dims[j];
        }
        if (grows && k != K_SEQ) {
            setting(i, f, ":maxDims", [&](Emit & e) {
                e.head('D', std::vector<u64>(1, r));
                for (u64 x : d.space.maxdims) {
                    const double y = x == UNDEF ? std::numeric_limits<double>::infinity() : (double)x;
                    Bytes o(8);
                    Conv().run(*nativeOf(mkfloat(8)), (const u8*)&y, *mkfloat(8), o.data(), 1);
                    e.raw(o.data(), 8);
                }
            });
        }
        if (!d.fill.empty() && (k == K_NUM || k == K_BOOL || k == K_CPX)) {
            setting(i, f, ":default", [&](Emit & e) {
                if (k == K_CPX) {
                    e.head(markOf(partOf(t)), std::vector<u64>(1, 2));
                    e.raw(d.fill.data(), d.fill.size());
                    return;
                }
                e.b(k == K_BOOL ? 'U' : markOf(t));
                e.raw(d.fill.data(), d.fill.size());
            });
        }
        const u64 n = d.space.cls ? d.space.npoints() * t.size : 0;
        const bool none = d.st.cls == 1 && d.st.addr == UNDEF;
        if ((d.st.cls == 2 && (k == K_NUM || k == K_BOOL || (k == K_CPX && r > 1))) || (none && k == K_NUM && r && n > (1u << 20))) {
            if (d.filters.empty() || !d.filters.back().cd.empty()) {     // 0: not compressed
                const u64 level = d.filters.empty() ? 0 : d.filters.back().cd[0];
                if (d.st.cls == 2) {
                    setting(i, f, ":zipLevel", [&](Emit & e) {
                        e.num(level);
                    });
                }
            }
            tiles(d, i, grows);
            return;
        }
        Src s = {nullptr, 0, 0, nullptr};
        if (d.st.cls == 0) {
            s = Src{d.st.inl.data(), 0, n, nullptr};
        } else if (none || d.st.cls == 2) {
            Bytes v((size_t)n);
            blank(d, v);
            const std::vector<u64> all = strides(d.space.dims, false), in = strides(d.st.cdims, false);
            for (auto it = d.chunks.begin(); it != d.chunks.end(); ++it) {
                Bytes b2;
                const u8* p = jdUnpack(d, it->second, b2);
                u64 o = 0;
                for (size_t j = 0; j < r; j++) {
                    o += it->first[j] * d.st.cdims[j] * all[j];
                }
                std::vector<u64> e(r);
                for (size_t j = 0; j < r; j++) {
                    e[j] = std::min(d.st.cdims[j], d.space.dims[j] - it->first[j] * d.st.cdims[j]);
                }
                copyBox(p, in, v.data() + o * t.size, all, e, t.size);
            }
            s = made(v);
        } else {
            s = memory(&d.st.addr, n);
            if (!s.p && !(jdPlain(t) || k == K_ENUM) ) {        // back to memory: its place may not stay
                Bytes v((size_t)n);
                f->read(s.at, v.data(), v.size());
                d.st.addr = jdAlloc(f, n);
                f->write(d.st.addr, v.data(), v.size());
                s = memory(&d.st.addr, n);
            } else if (!s.p && (n < kCopy || k == K_ENUM)) {
                Bytes v((size_t)n);
                f->read(s.at, v.data(), v.size());
                s = made(v);
            }
        }
        array(t, d.space, s, i);
    }
    void tiles(Dataset& d, const Info& i, bool grows) {
        const Type& t = *d.ftype;
        const Kind k = kindOf(t);
        const Type& e = k == K_CPX ? partOf(t) : t;
        const size_t r = d.space.dims.size(), es = elemOf(t);
        const char m = k == K_BOOL ? 'U' : markOf(e), dm = grows ? 'M' : 0;     // a size that changes keeps its width
        const std::vector<u64> cd = d.st.cls == 2 ? d.st.cdims : d.space.dims;
        std::vector<u64> grid(r), sc(r, 0);
        for (size_t j = 0; j < r; j++) {
            grid[j] = (d.space.dims[j] + cd[j] - 1) / cd[j];
        }
        const u64 cnt = Bj::product(grid, 1ull << 32);
        b('{');
        info(i);
        key("_ArrayType_", 11);
        str(k == K_BOOL ? "logical" : nameOf(e));
        key("_ArraySize_", 11);
        list(d.space.dims, dm);
        if (k == K_CPX) {
            key("_ArrayIsComplex_", 16);
            b('T');
        }
        const bool sh = !d.filters.empty() && d.filters[0].id == 2;
        if (sh) {
            key("_ArrayShuffle_", 14);
            num(es);
        }
        key("_ArrayZipSize_", 14);
        list(d.space.dims, dm);
        key("_ArrayZipType_", 14);
        str(!d.filters.empty() && d.filters.back().id == 1 ? "zlib" : "zstd");
        key("_ArrayChunks_", 13);
        list(cd);
        key("_ArrayZipData_", 14);
        b('[');
        const Mark start = mark();
        std::vector<Mark> at;
        u64 total = 0;
        auto it = d.chunks.begin();
        std::mutex mx;
        for (u64 c = 0; c < cnt; c++) {
            while (it != d.chunks.end() && it->first < sc) {
                ++it;
            }
            const bool has = it != d.chunks.end() && it->first == sc && it->second.addr != UNDEF;
            if (has) {
                std::vector<u64> ext(r);
                for (size_t j = 0; j < r; j++) {
                    ext[j] = std::min(cd[j], d.space.dims[j] - sc[j] * cd[j]);
                }
                if (ext != (it->second.ext.empty() ? cd : it->second.ext)) {    // the array grew or shrank since
                    Bytes v;
                    const u8* p = jdUnpack(d, it->second, v);
                    if (p != v.data()) {
                        v.assign(p, p + d.chunkBytes());
                    }
                    d.storeChunk(sc, v, mx);
                }
                const Chunk& ch = it->second;
                const Src s = memory(&it->second.addr, ch.size);
                if (!s.p) {
                    pad();
                }
                at.push_back(mark());
                head(ch.mask ? m : 'U', std::vector<u64>(1, ch.mask ? ch.size / es : ch.size));
                bytes(s);
                total += ch.size + 32;
            } else {
                at.push_back(mark());
                if (d.fill.empty()) {
                    b('Z');
                } else if (k == K_CPX) {
                    Bytes v((size_t)d.chunkBytes());
                    blank(d, v);
                    d.storeChunk(sc, v, mx);
                    it = d.chunks.find(sc);
                    const Chunk& ch = it->second;
                    head(ch.mask ? m : 'U', std::vector<u64>(1, ch.mask ? ch.size / es : ch.size));
                    bytes(memory(&it->second.addr, ch.size));
                } else {
                    b(m);
                    raw(d.fill.data(), es);
                }
            }
            for (size_t j = r; j-- > 0;) {
                if (++sc[j] < grid[j]) {
                    break;
                }
                sc[j] = 0;
            }
        }
        const Mark stop = mark();
        b(']');
        if (cnt > 7) {                              // where each chunk starts, and the list ends
            const int w4 = total < (3ull << 30) ? 4 : 8;
            key("_ArrayChunkIndex_", 17);
            head(w4 == 4 ? 'm' : 'M', std::vector<u64>(1, cnt + 1));
            at.push_back(stop);
            for (const Mark& x : at) {
                patch.push_back(Patch{mark(), x, start, w4, 1});
                le(0, w4);
            }
        }
        b('}');
    }

    /* ---- groups ---- */
    bool fixed(u64 addr) {                          // its elements are in the file, right after its head
        const auto it = f->dsets.find(addr);
        return it != f->dsets.end() && !it->second->node->jd && it->second->st.cls == 1 && it->second->st.addr < JD_NODE;
    }
    void jump(const std::string& path, bool hard) {
        b('{');
        key("_DataLink_", 10);
        if (hard) {
            b('{');
            key("URI", 3);
            str(path);
            key("LinkType", 8);
            str("hard", 4);
            b('}');
        } else {
            str(path);
        }
        b('}');
    }
    static std::string pathOf(const std::string& base, const std::string& h5) {      // of a soft link's target
        std::vector<std::string> v;
        std::string p = base;
        if (!h5.empty() && h5[0] == '/') {
            p = "$";
        }
        v.push_back(p);
        size_t i = 0;
        while (i < h5.size()) {
            size_t j = h5.find('/', i);
            j = j == std::string::npos ? h5.size() : j;
            const std::string s = h5.substr(i, j - i);
            if (!s.empty() && s != ".") {
                v.push_back(member(v.back(), keyName(s)));
            }
            i = j + 1;
        }
        return v.back();
    }
    void members(Node& g, const std::string& path, bool list, const std::map<std::string, Original>* was) {
        const std::vector<Link> v = storedLinks(g);
        for (size_t j = 0; j < v.size(); j++) {
            const Link& l = v[j];
            const std::string k = keyName(l.name), p = list ? item(path, j) : member(path, k);
            if (was && l.kind == 0 && !w.each) {
                const auto o = was->find(l.name);
                if (o != was->end() && o->second.at == l.addr && untouched(o->second.key, o->second.end)) {
                    const u64 a = o->second.key, n = o->second.end - a, head = l.addr - 1 - a;
                    const Src s = {w.inmem || (closing&& n < kCopy) ? f->jd->p + a : nullptr, a, n, nullptr};
                    if (!s.p) {
                        pad();
                    }
                    Mark m = mark();
                    bytes(s);
                    if (path == "$") {
                        m.off += head;
                        top.push_back(Top{p, m, mark()});
                    }
                    continue;
                }
            }
            if (l.kind == 0 && fixed(l.addr)) {
                pad();
            }
            if (!list) {
                key(k);
            }
            const Mark m = mark();
            if (l.kind == 0) {
                object(l.addr, p);
            } else if (l.kind == 1) {
                jump(pathOf(path, l.target), false);
            } else {
                const std::string t = pathOf("$", l.target);
                jump(t == "$" ? l.extfile : l.extfile + ":" + t, false);
            }
            if (path == "$") {
                top.push_back(Top{p, m, mark()});
            }
        }
    }
    bool untouched(u64 a, u64 e) const {            // the address of T, F and Z is where they end
        const auto it = w.touched.upper_bound(a);
        return it == w.touched.end() || *it > e;
    }
    void object(u64 addr, const std::string& path) {
        const NodeP n = f->node(addr);
        if (n->refs() > 1) {
            const auto it = first.insert(std::make_pair(addr, path));
            if (!it.second) {
                jump(it.first->second, true);
                return;
            }
        }
        switch (n->kind()) {
            case N_DATASET:
                dataset(*datasetOf(f, n));
                return;
            case N_TYPE:
                fail("a JData file cannot hold named types");
            default:
                break;
        }
        Info i;
        const std::map<std::string, Original>* was = nullptr;
        bool list = false;
        if (addr < JD_NODE) {                       // changed since it was read: what is left of it stays
            const JWriter::Saved& o = save(*n);
            was = &o.was;
            list = o.list;
            std::set<std::string> kept;
            const std::vector<Attr> now = listAttrs(*n);
            for (size_t k = 0; k < o.attrs.size() && !w.stubs; k++) {
                const OriginalAttr& x = o.attrs[k];
                bool keep = x.setting;
                for (size_t j = 0; j < now.size() && !keep; j++) {
                    keep = now[j].name == x.name && sameAttr(f, now[j], x);
                }
                if (keep) {
                    i.kept.insert(i.kept.end(), o.text[k].begin(), o.text[k].end());
                    kept.insert(x.name);
                }
            }
            for (const Attr& x : now) {
                if (!kept.count(x.name)) {
                    i.attrs.push_back(x);
                }
            }
            const std::vector<Link> v = storedLinks(*n);
            for (size_t j = 0; j < v.size(); j++) {
                list = list && v[j].name == std::to_string((unsigned long long)j);
            }
            list = list && !i.any();
        } else {
            i.attrs = listAttrs(*n);
        }
        b(list ? '[' : '{');
        info(i);
        members(*n, path, list, was);
        b(list ? ']' : '}');
    }
    const JWriter::Saved& save(Node& n) {
        const auto it = w.saved.find(n.addr);
        if (it != w.saved.end()) {
            return it->second;
        }
        JWriter::Saved& o = w.saved[n.addr];
        o.list = originals(f, n.addr, o.was);
        originalAttrs(f, n.addr, o.attrs);
        std::vector<Attr> now = listAttrs(n);
        std::vector<size_t> same(o.attrs.size(), (size_t)UNDEF);
        for (size_t k = 0; k < o.attrs.size(); k++) {
            const OriginalAttr& x = o.attrs[k];
            o.text.push_back(Bytes(f->jd->p + x.key, f->jd->p + x.end));
            for (size_t j = 0; j < now.size() && !x.setting; j++) {
                if (now[j].name == x.name && sameAttr(f, now[j], x)) {
                    same[k] = j;
                }
            }
        }
        ownAttrs(n);
        now = listAttrs(n);
        for (size_t k = 0; k < o.attrs.size(); k++) {
            OriginalAttr& x = o.attrs[k];
            if (same[k] != (size_t)UNDEF) {
                x.a = now[same[k]];                 // from now on, compared as it is
                x.json = false;
            } else if (!x.setting) {
                x.name.clear();                     // it was changed
            }
        }
        return o;
    }
};

/* ---------------------------------------------------------------- the file */
/* the table before the document (JSON-Mmap): where it is, and its members when they are large */
static void mmapTable(Emit& e, const Mark& b, const Mark& end, u64 size, Bytes& out, std::vector<std::pair<size_t, Patch> >& fix) {
    Emit t(e.f, e.closing);
    const Mark zero = {0, 0};
    auto place = [&](const Mark & x, const Mark & y) {      // start, counted from 1 after the table; length
        t.b('[');
        t.b('L');
        fix.push_back(std::make_pair(t.text.size(), Patch{zero, x, zero, 8, 1}));
        t.le(0, 8);
        t.b('L');
        fix.push_back(std::make_pair(t.text.size(), Patch{zero, y, x, 8, 0}));
        t.le(0, 8);
        for (int i = 0; i < 2; i++) {
            t.b('L');
            t.le(0, 8);
        }
        t.b(']');
        t.b(']');
    };
    t.raw("[[", 2);
    t.str("MmapVersion", 11);
    t.str("0.5", 3);
    t.raw("][C$", 4);
    place(b, end);
    if (e.top.size() * 1000 < size) {
        for (const Emit::Top& m : e.top) {
            t.b('[');
            t.str(m.path);
            place(m.b, m.e);
        }
    }
    t.b(']');
    out.swap(t.text);
}

struct Copy {                                       // to a place in the new document
    u64 to;
    const u8* p;                // null: no-ops
    u64 n;
};
static void writeAll(File* f, const std::vector<Copy>& v, u64 end) {
    u64 sum = 0;
    for (const Copy& c : v) {
        sum += c.n;
    }
    if (sum >= kInFile && nthreads() > 1 && !(f->jw && f->jw->inmem)) {
        if (u8* const out = f->mapOut(0, end)) {
            const u64 part = 2u << 20;
            std::vector<Copy> w;
            for (const Copy& c : v) {
                for (u64 o = 0; o < c.n; o += part) {
                    w.push_back(Copy{c.to + o, c.p ? c.p + o : nullptr, std::min(part, c.n - o)});
                }
            }
            // small pieces together
            std::vector<size_t> cut(1, 0);
            u64 have = 0;
            for (size_t i = 0; i < w.size(); i++) {
                have += w[i].n;
                if (have >= part || i + 1 == w.size()) {
                    cut.push_back(i + 1);
                    have = 0;
                }
            }
            pfor(cut.size() - 1, nthreads(), [&](size_t k) {
                for (size_t i = cut[k]; i < cut[k + 1]; i++) {
                    if (w[i].p) {
                        memcpy(out + w[i].to, w[i].p, (size_t)w[i].n);
                    } else {
                        memset(out + w[i].to, 'N', (size_t)w[i].n);
                    }
                }
            });
            f->unmapOut(out, 0, end);
            return;
        }
    }
    Bytes buf;
    u64 at = 0;
    auto go = [&]() {
        if (!buf.empty()) {
            f->put(at, buf.data(), buf.size());
            buf.clear();
        }
    };
    if (v.size() > 1) {
        buf.reserve((size_t)std::min<u64>(sum, 1u << 20));
    }
    for (const Copy& c : v) {
        if (buf.size() && (c.to != at + buf.size() || buf.size() + c.n > (1u << 20))) {
            go();
        }
        if (c.p && c.n >= (256u << 10)) {
            f->put(c.to, c.p, (size_t)c.n);
            continue;
        }
        if (buf.empty()) {
            at = c.to;
        }
        if (c.p) {
            buf.insert(buf.end(), c.p, c.p + c.n);
        } else {
            u64 left = c.n;
            while (left) {                          // (a large gap in pieces)
                const u64 k = std::min<u64>(left, 1u << 20);
                buf.insert(buf.end(), (size_t)k, 'N');
                left -= k;
                if (buf.size() >= (1u << 20)) {
                    const u64 next = at + buf.size();
                    go();
                    at = next;
                }
            }
        }
    }
    go();
}

static u64 placeOf(const Emit& e, const Mark& m, u64 end) {
    return m.seg < e.seg.size() ? e.seg[m.seg].pos + m.off : end;
}

/* chunks in memory to the end of the file, as they are: a later flush puts them in order */
static void park(File* f, Emit& e) {
    std::vector<Copy> v;
    std::vector<std::pair<u64*, u64> > to;
    u64 at = (f->eof + 4095) / 4096 * 4096;
    for (Seg& s : e.seg) {
        if (s.kind == S_MEM && s.slot) {
            at += 32;                               // for its head, should it stay here
            v.push_back(Copy{at, s.p, s.n});
            to.push_back(std::make_pair(s.slot, at));
            at += s.n;
        }
    }
    if (v.empty()) {
        return;
    }
    u64 have = f->eof;                              // the gaps, as no-ops
    std::vector<Copy> all;
    for (const Copy& c : v) {
        all.push_back(Copy{have, nullptr, c.to - have});
        all.push_back(c);
        have = c.to + c.n;
    }
    f->eof = have;
    writeAll(f, all, have);
    for (auto& x : to) {
        jdFree(f, *x.first);
        *x.first = x.second;
    }
}

static void store(File* f, bool closing, bool spill) {
    JWriter& w = *f->jw;
    for (auto it = f->nodes.begin(); it != f->nodes.end(); ++it) {
        if (it->second->dirty) {
            it->second->dirty = false;
            w.changed = true;
            if (it->first < JD_NODE) {
                w.touched.insert(it->first);
            }
        }
    }
    for (auto it = f->dsets.begin(); it != f->dsets.end(); ++it) {
        Dataset& d = *it->second;
        if (d.st.cls == 2 && !d.node->jd) {
            if (!spill) {
                d.syncChunks();
            }
            if (d.idirty) {
                d.idirty = false;
                w.changed = true;
                if (it->first < JD_NODE) {
                    w.touched.insert(it->first);
                }
            }
        }
    }
    if (!w.changed) {
        return;
    }
    Emit e(f, closing);
    const Mark b = e.mark();
    e.object(f->root, "$");
    e.cut();
    const Mark end = e.mark();
    for (auto it = f->nodes.begin(); it != f->nodes.end(); ++it) {
        it->second->dirty = false;                  // arrays that were taken over on the way
    }
    u64 size = 0;
    for (const Seg& s : e.seg) {
        size += s.n;
    }
    Bytes table;
    std::vector<std::pair<size_t, Patch> > fix;
    mmapTable(e, b, end, size, table, fix);

    // the layout: arrays in the file stay where they are, if what comes before them fits
    bool fits = !w.moved && !w.inmem && (closing || !e.strays);
    u64 pos = table.size(), waste = 0;
    size_t room = (size_t)UNDEF;
    for (size_t i = 0; i < e.seg.size() && fits; i++) {
        Seg& s = e.seg[i];
        if (s.kind == S_PAD) {
            room = i;
        } else if (s.kind == S_FILE) {
            if (s.at < pos || (s.at > pos && room == (size_t)UNDEF)) {
                fits = false;
            } else if (s.at > pos) {
                e.seg[room].n = s.at - pos;
                waste += s.at - pos;
                pos = s.at;
            }
            room = (size_t)UNDEF;
        }
        pos += s.n;
    }
    fits = fits && !(closing && waste > pos / 8 + 65536);
    if (!fits && spill) {
        park(f, e);
        w.changed = true;
        return;
    }
    pos = table.size();
    for (Seg& s : e.seg) {
        if (s.kind == S_PAD && !fits) {
            s.n = 0;
        }
        s.pos = pos;
        pos += s.n;
    }
    for (const Patch& p : e.patch) {
        putle(&e.text[(size_t)(e.seg[p.at.seg].at + p.at.off)], placeOf(e, p.to, pos) - placeOf(e, p.from, pos) + (u64)p.add, p.w);
    }
    for (const auto& x : fix) {
        const Patch& p = x.second;
        const u64 v = placeOf(e, p.to, pos) + (u64)p.add - (p.add ? table.size() : placeOf(e, p.from, pos));
        putle(&table[x.first], v, p.w);
    }
    std::deque<Bytes> held;
    std::vector<Copy> v;
    v.push_back(Copy{0, table.data(), table.size()});
    for (const Seg& s : e.seg) {
        if (!s.n || (fits && s.kind == S_FILE)) {
            continue;
        }
        Copy c = {s.pos, s.kind == S_TEXT ? e.text.data() + s.at : s.p, s.n};
        if (s.kind == S_FILE) {
            if (held.empty()) {
                f->cover(0, f->eof);
            }
            held.push_back(Bytes());
            c.p = f->view(s.at, (size_t)s.n, held.back());
        }
        v.push_back(c);
    }
    bool here = true;                               // the file that is open holds the new document
    if (fits || w.inmem) {
        writeAll(f, v, pos);
    } else if (FileP t = f->beside()) {
        // a new file, which then takes the name: a failure on the way leaves the old one
        writeAll(t.get(), v, pos);
        f->takeName(*t);
        if (closing || !w.src) {
            f->adopt(*t);
        } else {
            here = false;                           // what was not changed is still read from the old one
            w.moved = true;
        }
    } else if (w.src && !closing) {
        fail("the document does not fit its file, and no other can be made in its folder");
    } else {
        for (Copy& c : v) {                         // over what is read: all of it first
            if (c.p) {
                held.push_back(Bytes(c.p, c.p + c.n));
                c.p = held.back().data();
            }
        }
        writeAll(f, v, pos);
    }
    w.changed = false;
    if (here) {
        f->eof = pos;
        f->fitSize();
    }
    if (closing) {
        return;
    }
    if (here && !w.inmem) {
        for (const Seg& s : e.seg) {
            if (s.slot && (s.kind == S_MEM || s.kind == S_FILE) && *s.slot != s.pos) {
                const u64 old = *s.slot;
                *s.slot = s.pos;
                if (old >= JD_MEM) {
                    jdFree(f, old);
                }
            }
        }
        w.newbytes = w.newnodes = 0;
    }
}

void jdFlush(File* f, bool closing) {
    f->flushTail();
    store(f, closing, false);
}
void jdSpill(File* f) {
    JWriter& w = *f->jw;
    if (w.used <= w.limit || w.inmem) {
        return;
    }
    f->flushTail();
    store(f, false, true);
    w.limit = std::max<u64>(kLimit, 2 * w.used);
}
void jdCreate(File* f) {
    f->jw.reset(new JWriter());
    f->eof = 0;
    const NodeP r = f->newNode(160);
    makeGroup(*r, 3);
    r->fresh = false;
    f->root = r->addr;
}

/* links and records that lead from one place of the document to another */
static u64 scan(const Bj& b, Ref r, JWriter& w, int depth = 0) {
    if ((r.m != '{' && r.m != '[') || depth > kMaxDepth) {
        return b.skip(r, depth);
    }
    const Head h = b.head(r.at);
    if (h.type) {
        return b.skip(r, depth);
    }
    u64 end = 0;
    b.each(r, h, [&](const std::string & k, u64, Ref c) {
        if (r.m == '{') {
            w.stubs = w.stubs || k == "_DataReplace_";
            w.each = w.each || w.stubs || k == "LinkType";
        }
        return scan(b, c, w, depth + 1);
    }, &end);
    return end;
}
void jdEdit(File* f) {
    JFile& j = *f->jd;
    if (!f->root) {
        fail("'%s' cannot be changed: its root is not an object", f->path.c_str());
    }
    f->jw.reset(new JWriter());
    JWriter& w = *f->jw;
    w.src = j.n;
    w.inmem = !j.own.empty();
    scan(Bj(j), j.doc, w);
    if (w.each) {                                   // all objects, and how many names each has
        std::map<u64, u32> names;
        std::vector<u64> todo(1, f->root);
        names[f->root] = 1;
        while (!todo.empty()) {
            const NodeP n = f->node(todo.back());
            todo.pop_back();
            if (n->kind() != N_GROUP) {
                continue;
            }
            for (const Link& l : listLinks(*n)) {
                if (l.kind == 0 && !names[l.addr]++) {
                    todo.push_back(l.addr);
                }
            }
        }
        for (const auto& x : names) {
            if (x.second > 1) {
                f->node(x.first)->setRefs(x.second);
                f->node(x.first)->dirty = false;
            }
        }
    }
    w.changed = false;
}

} // namespace nh5
#endif
