/*
 * NeoH5 - JData documents in BJData (.pmat and similar files), shown as HDF5 objects
 *
 * Each value of the document is a node with the header messages that an HDF5 file would hold, made
 * when it is first looked at; its address is the place of the value in the file. The rest of the
 * library works on nodes and does not know where they come from. Written from the BJData, JData and
 * JSON-Mmap specifications (https://github.com/NeuroJSON); the mapping is in docs/pmat.md.
 *
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "jdata.hpp"

#if defined(NEOH5_NO_JDATA) || defined(NEOH5_EXTERNAL_DEFLATE)      // built without it, or without src/jdai
namespace nh5 {

bool isJData(const std::string&) {
    return false;
}

bool jdOpen(File*) {
    return false;
}

NodeP jdNode(File*, u64) {
    return NodeP();
}

const u8* jdHeap(File*, u64, u32, Bytes&) {
    return nullptr;
}

Bytes jdAll(File*, JArray&) {
    return Bytes();
}

void jdLoad(Dataset&) {
}

void jdReady(Dataset&) {
}

} // namespace nh5
#else
#include "jdoc.hpp"

namespace nh5 {

struct Leaf {
    char m;                     // 'T', 'Z', a number's or character's marker, 'S' of len bytes, or:
    u64 len;                    // 'd'ictionary: bytes of an index; 'o'ffsets: bytes of an offset
    size_t to;                  // place in the record
    std::vector<std::pair<u64, u64> > words;
    u64 bytes() const {
        return m == 1 || m == 2 ? len : m == 'S' ? len : m == 'Z' ? 0 : m == 'T' ? 1 : (u64)width(m);
    }
};
static TypeP schemaType(const Bj& b, u64& at, bool obj, size_t& off, std::vector<Leaf>& leaves, int depth) {
    if (depth > 32) {
        fail("BJData: nested too deeply");
    }
    TypeP rec(new Type());
    rec->cls = T_COMPOUND;
    const size_t start = off;
    u64 k = 0;
    bool alike = !obj;
    while (b.noops(at) != (obj ? '}' : ']')) {
        Field fd;
        fd.name = obj ? linkName(b.text(at)) : std::to_string((unsigned long long)k);
        fd.off = off - start;
        k++;
        const char m = b.mark(at);
        Leaf l;
        l.m = m;
        l.len = 0;
        l.to = off;
        if (m == '{' || (m == '[' && b.noops(at) != '$')) {
            fd.type = schemaType(b, at, m == '{', off, leaves, depth + 1);
        } else {
            if (m == 'S' || m == 'H') {
                l.m = 'S';
                l.len = b.size(at);
                fd.type = mkstr((size_t)std::max<u64>(1, l.len), false, 1, 1);
            } else if (m == '[') {
                at++;
                const char t = (char)b.p[at++];
                if (t == 'S' || t == 'H') {
                    b.mark(at);
                    u64 c = b.size(at);
                    l.m = 1;
                    l.len = c <= 255 ? 1 : c <= 65535 ? 2 : c <= 0xffffffffull ? 4 : 8;
                    for (; c > 0; c--) {
                        const u64 n = b.size(at);
                        l.words.push_back(std::make_pair(at, n));
                        at += n;
                    }
                } else {
                    b.mark(at);
                    l.m = 2;
                    l.len = (u64)width(t);
                }
                fd.type = textType();
            } else if (m == 'T') {
                fd.type = boolType();
            } else if (m == 'Z') {
                leaves.push_back(l);
                alike = false;
                continue;                           // holds nothing: not a field
            } else {
                fd.type = markType(m);
            }
            if (!fd.type) {
                fail("BJData: bad schema");
            }
            off += fd.type->size;
            leaves.push_back(l);
        }
        if (!rec->fields.empty() && alike) {
            alike = same(*rec->fields[0].type, *fd.type);
        }
        rec->fields.push_back(fd);
    }
    at++;
    rec->size = off - start;
    if (rec->fields.empty()) {
        fail("BJData: records without data");
    }
    if (alike) {                                    // a fixed array of one type
        TypeP a(new Type()), e = rec->fields[0].type;
        a->cls = T_ARRAY;
        a->size = rec->size;
        a->adims.push_back(rec->fields.size());
        if (e->cls == T_ARRAY) {
            a->adims.insert(a->adims.end(), e->adims.begin(), e->adims.end());
            e = e->base;
        }
        a->base = e;
        return a;
    }
    return rec;
}
u64 Bj::skipRecords(const Head& h, bool obj) const {
    std::vector<Leaf> v;
    size_t off = 0;
    u64 at = h.schema;
    schemaType(*this, at, true, off, v, 0);
    u64 rec = 0;
    for (size_t i = 0; i < v.size(); i++) {
        rec += v[i].bytes();
    }
    (void)obj;
    if (!rec || h.data > n || h.count > (n - h.data) / rec) {
        fail("truncated BJData");
    }
    at = h.data + h.count * rec;
    for (size_t i = 0; i < v.size(); i++)
        if (v[i].m == 2) {                          // offsets, then the text they cut
            const u64 w = v[i].len;
            if (h.count >= (n - at) / w) {
                fail("truncated BJData");
            }
            const u64 k = getle(p + at + h.count * w, (int)w);
            at += (h.count + 1) * w;
            need(at, k);
            at += k;
        }
    return at;
}
JArrayP Doc::records(Ref r, const Head& h) {
    std::shared_ptr<std::vector<Leaf> > v(new std::vector<Leaf>());
    size_t size = 0;
    u64 at = h.schema;
    TypeP t = schemaType(b, at, true, size, *v, 0);
    const u64 end = b.skipRecords(h, r.m == '{');
    u64 rec = 0;
    bool plain = r.m == '[';
    for (size_t i = 0; i < v->size(); i++) {
        rec += (*v)[i].bytes();
        plain = plain && (*v)[i].m > 2 && (*v)[i].m != 'T' && ((*v)[i].m != 'S' || (*v)[i].len);
    }
    if (plain) {                                    // as HDF5 would store it
        return inFile(t, h.dims, false, h.col, h.data);
    }
    JArrayP a(new JArray());
    a->type = t;
    a->space = shapeOf(h.dims, false);
    a->stored = end - h.data;
    const Bj bj = b;
    const bool columns = r.m == '{';
    a->make = [bj, h, v, rec, size, columns]() {
        const u64 n = h.count;
        Bytes o((size_t)(n * size), 0);
        u64 s = h.data, tables = h.data + n * rec;
        for (size_t k = 0; k < v->size(); k++) {
            const Leaf& l = (*v)[k];
            const u64 w = l.bytes(), step = columns ? w : rec;
            const u8* p = bj.p + s;
            u8* d = n ? &o[0] + l.to : nullptr;
            if (l.m == 'T') {
                for (u64 i = 0; i < n; i++) {
                    d[i * size] = p[i * step] == 'T' || p[i * step] == 1;
                }
            } else if (l.m == 1) {
                for (u64 i = 0; i < n; i++) {
                    const u64 x = getle(p + i * step, (int)w);
                    if (x >= l.words.size()) {
                        fail("BJData: a dictionary index out of range");
                    }
                    putId(d + i * size, l.words[(size_t)x].second, l.words[(size_t)x].first, l.words[(size_t)x].second);
                }
            } else if (l.m == 2) {
                const u8* q = bj.p + tables;
                const u64 text = tables + (n + 1) * w, last = getle(q + n * w, (int)w);
                for (u64 i = 0; i < n; i++) {
                    const u64 x = getle(p + i * step, (int)w);
                    const u64 lo = x < n ? getle(q + x * w, (int)w) : 1, hi = x < n ? getle(q + (x + 1) * w, (int)w) : 0;
                    if (lo > hi || hi > last) {
                        fail("BJData: a bad offset table");
                    }
                    putId(d + i * size, hi - lo, text + lo, hi - lo);
                }
                tables = text + last;
            } else if (w && n) {
                moveRun(p, step, d, size, n, (size_t)w);
            }
            s += columns ? n * w : w;
        }
        return h.col ? toRows(o.data(), h.dims, true, size) : o;
    };
    return a;
}

/* ---- lists ---- */
struct Flat {                                       // the numbers of nested lists of equal lengths
    std::vector<u64> dims;
    std::vector<i64> ints;
    std::vector<double> reals;
    bool real = false, big = false, truth = false, number = false;
};
static bool flatten(const Bj& b, Ref r, size_t level, Flat& o) {
    const Head h = b.head(r.at);
    if (r.m != '[' || h.type || level > 16) {
        return false;
    }
    u64 n = 0;
    bool ok = true;
    b.each(r, h, [&](const std::string&, u64, Ref c) -> u64 {
        n++;
        if (!ok) {
            return 0;
        }
        if (c.m == '[') {
            ok = (o.dims.size() > level + 1 || (n == 1 && level + 1 == o.dims.size())) && flatten(b, c, level + 1, o);
            return 0;
        }
        ok = (isNum(c.m) || c.m == 'T' || c.m == 'F') && (o.dims.size() == level + 1);
        if (!ok) {
            return 0;
        }
        double y = 0;
        i64 x = 0;
        if (isInt(c.m)) {
            x = b.intAt(c.at, c.m);
            o.big = o.big || (c.m == 'M' && x < 0);
            y = c.m == 'M' ? (double)(u64)x : (double)x;
            o.number = true;
        } else if (isNum(c.m)) {
            b.need(c.at, width(c.m));
            Conv().run(*markType(c.m), b.p + c.at, *nativeOf(mkfloat(8)), (u8*)&y, 1);
            o.real = o.number = true;
        } else {
            x = c.m == 'T';
            y = (double)x;
            o.truth = true;
        }
        o.ints.push_back(x);
        o.reals.push_back(y);
        return 0;
    });
    return ok && o.dims[level] == n;
}
JArrayP Doc::list(Ref r, const Head& h, int) {
    if (!h.type && !h.counted && h.data < b.n && b.p[h.data] == 'S') {     // most likely all are texts
        Bytes o;
        size_t k = 0;
        u64 at = h.data;
        while (b.noops(at) == 'S') {
            at++;
            const u64 len = b.size(at);
            b.need(at, len);
            if (o.size() < 16 * (k + 1)) {
                o.resize(std::max<size_t>(1024, 2 * o.size()));
            }
            putId(&o[16 * k++], len, at, len);
            at += len;
        }
        if (b.noops(at) == ']') {
            o.resize(16 * k);
            return fromRows(textType(), shapeOf(std::vector<u64>(1, k), false), o);
        }
    }
    u64 n = 0, text = 0, typed = 0, len = 0;
    char m = 0;
    bool even = true;
    std::vector<u64> dims;
    b.each(r, h, [&](const std::string&, u64, Ref c) -> u64 {
        n++;
        text += c.m == 'S' || c.m == 'C' || c.m == 'Z';
        if (c.m == '[' && typed + 1 == n) {
            const Head g = b.head(c.at);
            if (width(g.type) && g.type != 'C' && g.dims.size() == 1 && (!m || m == g.type)) {
                even = even && (!m || len == g.count);
                m = g.type;
                len = g.count;
                typed++;
            }
        }
        return 0;
    });
    if (!n) {
        return fromRows(mkfloat(8), shapeOf(std::vector<u64>(1, 0), false), Bytes());
    }
    if (text == n || typed == n) {
        const bool seq = typed == n;
        TypeP t = textType();
        if (seq && !even) {
            t.reset(new Type());
            t->cls = T_VLEN;
            t->size = 16;
            t->base = markType(m);
        }
        Bytes o;
        const size_t w = seq ? (size_t)width(m) : 1;
        b.each(r, h, [&](const std::string&, u64, Ref c) -> u64 {
            u64 at = c.at, k = 0;
            if (seq) {
                const Head g = b.head(c.at);
                at = g.data;
                k = g.count;
            } else if (c.m == 'S') {
                k = b.size(at);
            } else if (c.m == 'C') {
                k = 1;
            } else {
                at = 0;
            }
            b.need(at, k * w);
            if (seq && even) {
                o.insert(o.end(), b.p + at, b.p + at + k * w);
            } else {
                o.resize(o.size() + 16);
                putId(&o[o.size() - 16], k, at, k * w);
            }
            return 0;
        });
        dims.push_back(n);
        if (seq && even) {
            dims.push_back(len);
            t = markType(m);
        }
        return fromRows(t, shapeOf(dims, false), o);
    }
    Flat fl;
    Ref q = r;                                      // the lengths, by the first list at each level
    for (;;) {
        const Head g = b.head(q.at);
        u64 k = 0;
        Ref first;
        if (g.type) {
            return JArrayP();
        }
        b.each(q, g, [&](const std::string&, u64, Ref c) -> u64 {
            if (!k++) {
                first = c;
            }
            return 0;
        });
        fl.dims.push_back(k);
        if (!k || first.m != '[' || fl.dims.size() > 16) {
            break;
        }
        q = first;
    }
    if (!flatten(b, r, 0, fl) || (fl.truth && fl.number)) {
        return JArrayP();
    }
    const Shape s = shapeOf(fl.dims, false);
    Bytes o(fl.ints.size() * (fl.truth ? 1 : 8));
    for (size_t i = 0; i < fl.ints.size(); i++) {
        if (fl.truth) {
            o[i] = (u8)fl.ints[i];
        } else {
            u64 v = (u64)fl.ints[i];
            if (fl.real) {
                memcpy(&v, &fl.reals[i], 8);
            }
            putle(&o[8 * i], v, 8);
        }
    }
    return fromRows(fl.truth ? boolType() : fl.real ? mkfloat(8) : mkint(8, !fl.big), s, o);
}

/* ---- enumerations ---- */
JArrayP Doc::enumeration(Ref keys, Ref values, const std::string& path, Fields& m, int depth) {
    TypeP t(new Type());
    t->cls = T_ENUM;
    if (keys.m != '[') {
        return JArrayP();
    }
    JArrayP v = array(values, member(path, "_EnumValue_"), depth + 1);
    if (!v || v->type->cls != T_INT) {
        return JArrayP();
    }
    const Ref ty = setting(m, ":type");
    std::string tn;
    if (ty.m && textOf(ty, tn) && tn == "string") {     // a list of texts, each distinct one stored once
        std::vector<Bytes> ids;
        bool texts = true;
        b.each(keys, b.head(keys.at), [&](const std::string&, u64, Ref c) -> u64 {
            u64 at = c.at;
            texts = texts && c.m == 'S';
            if (texts) {
                const u64 k = b.size(at);
                b.need(at, k);
                ids.push_back(Bytes(16));
                putId(ids.back().data(), k, at, k);
            }
            return 0;
        });
        if (!texts) {
            return JArrayP();
        }
        const u64 n = v->space.npoints();
        const Bytes raw = all(*v), x = converted(*v->type, raw.data(), *mkint(8, true), n);
        Bytes o((size_t)(16 * n), 0);
        for (u64 i = 0; i < n; i++) {
            const u64 k = getle(&x[(size_t)(8 * i)], 8);
            if (k >= 1 && k <= ids.size()) {
                memcpy(&o[(size_t)(16 * i)], ids[(size_t)k - 1].data(), 16);
            }
        }
        return grown(fromRows(textType(), v->space, o), m);
    }
    std::vector<u64> codes;
    TypeP base;
    auto inf = m.find("_DataInfo_");
    if (inf != m.end() && inf->second.m == '{') {
        b.each(inf->second, b.head(inf->second.at), [&](const std::string & k, u64, Ref c) -> u64 {
            if (k == ":enumCodes" && c.m == '[') {
                JArrayP a = list(c, b.head(c.at), 0);
                const Head h = b.head(c.at);
                if (width(h.type)) {
                    a = inFile(markType(h.type), h.dims, false, false, h.data);
                    base = a->type;
                }
                if (a && a->type->cls == T_INT) {
                    const Bytes raw = all(*a);
                    const Bytes x = converted(*a->type, raw.data(), *mkint(8, true), a->space.npoints());
                    for (size_t i = 0; i + 8 <= x.size(); i += 8) {
                        codes.push_back(getle(&x[i], 8));
                    }
                }
            }
            return 0;
        });
    }
    const TypeP from = v->type;
    t->base = codes.empty() ? from : base && base->cls == T_INT ? base : mkint(8, true);
    t->size = t->base->size;
    std::map<std::string, bool> seen;
    bool ok = true;
    const Head h = b.head(keys.at);
    b.each(keys, h, [&](const std::string&, u64 i, Ref c) -> u64 {
        std::string s;
        if (!textOf(c, s)) {
            json(c, s);
        }
        ok = ok && !s.empty() && s.find('\0') == std::string::npos && !seen[s];
        seen[s] = true;
        Bytes e(t->size);
        putle(e.data(), codes.empty() ? i + 1 : i < codes.size() ? codes[(size_t)i] : i + 1, (int)t->size);
        t->fields.push_back(Field{s, 0, TypeP()});
        t->evals.push_back(e);
        return 0;
    });
    if (!ok || t->fields.empty() || t->fields.size() > 65535) {
        return JArrayP();
    }
    if (codes.empty()) {
        v->type = t;
        return grown(v, m);
    }
    JArrayP a(new JArray());
    a->type = t;
    a->space = v->space;
    a->stored = v->stored;
    File* ff = f;
    a->make = [ff, v, from, codes, t]() {
        const Bytes raw = Doc(ff).all(*v);
        const u64 n = v->space.npoints();
        Bytes x = converted(*from, raw.data(), *mkint(8, true), n);
        for (size_t i = 0; i + 8 <= x.size(); i += 8) {
            const u64 k = getle(&x[i], 8);
            if (k >= 1 && k <= codes.size()) {
                putle(&x[i], codes[(size_t)k - 1], 8);
            }
        }
        return t->size == 8 ? x : converted(*mkint(8, true), x.data(), *t->base, n);
    };
    return a;
}

/* ---- annotated arrays ---- */
Ref Doc::setting(Fields& m, const char* name) {
    Ref r;
    auto inf = m.find("_DataInfo_");
    if (inf != m.end() && inf->second.m == '{') {
        b.each(inf->second, b.head(inf->second.at), [&](const std::string & k, u64, Ref c) -> u64 {
            if (k == name) {
                r = c;
            }
            return 0;
        });
    }
    return r;
}

JArrayP Doc::chunks(const Coding& z, const std::vector<u64>& size, bool col, bool cpx, const TypeP& ft, size_t es, Ref data, Fields& m, const std::string& path,
                    bool grows) {
    const std::string zp = member(path, "_ArrayZipData_");
    std::vector<u64> cd = numbers(m["_ArrayChunks_"], "_ArrayChunks_");
    const size_t r = size.size();
    if (cd.size() > r) {
        fail("bad _ArrayChunks_");
    }
    for (size_t i = 0; i < r; i++) {
        if (i >= cd.size()) {
            cd.push_back(size[i]);
        }
        if (!cd[i]) {
            fail("bad _ArrayChunks_");
        }
        if (!grows) {
            cd[i] = std::max<u64>(1, std::min(cd[i], size[i]));
        }
    }
    std::vector<u64> grid(r);
    for (size_t i = 0; i < r; i++) {
        grid[i] = (size[i] + cd[i] - 1) / cd[i];
    }
    const u64 tiles = Bj::product(grid, b.n);
    for (size_t i = 0; i < r; i++) {
        if (cd[i] > 0xffffffffull) {
            fail("bad _ArrayChunks_");
        }
    }
    Bj::product(cd, 0xffffffffull);
    JArrayP a(new JArray());
    a->type = ft;
    a->space = shapeOf(size, false);
    a->cdims = cd;
    a->chunked = true;
    a->stored = b.skip(data) - data.at;
    const size_t fs = ft->size;
    if (numel(cd) > 0xffffffffull / fs) {
        fail("chunk is larger than 4 GiB");
    }

    /* the places of the chunks: the index, when it fits, else a walk over the list */
    struct Places {
        std::vector<u64> at;
        std::mutex mtx;
    };
    std::shared_ptr<Places> pl(new Places());
    const Head h = b.head(data.at);
    if (data.m != '[' || h.type) {
        fail("_ArrayZipData_ is not a list of chunks");
    }
    Ref index;
    auto ix = m.find("_ArrayChunkIndex_");
    if (ix != m.end() && ix->second.m == '[') {
        index = ix->second;
    }
    File* ff = f;
    auto places = [pl, tiles, ff, index, data, h]() {
        std::lock_guard<std::mutex> lk(pl->mtx);
        if (!pl->at.empty() || !tiles) {
            return;
        }
        Doc d(ff);
        std::vector<u64> v;
        u64 end = 0;
        if (index.m) {
            const Head g = d.b.head(index.at);
            const int w = width(g.type);
            if ((g.type == 'm' || g.type == 'M') && g.count == tiles + 1) {
                u64 last = 0;
                for (u64 i = 0; i <= tiles; i++) {
                    const u64 o = getle(d.b.p + g.data + i * w, w);
                    if (o <= last || o >= d.b.n - data.at) {
                        break;
                    }
                    last = o;
                    end = data.at - 1 + o;
                    if (i < tiles) {
                        v.push_back(data.at - 1 + o);
                    } else if (d.b.p[data.at - 1 + o] != ']') {
                        v.clear();
                    }
                }
            }
        }
        /* an index that another program left behind unchanged: its last slot does not end the list */
        for (size_t i = 0; v.size() == tiles && i < 2; i++) {
            u64 at = v[i ? (size_t)tiles - 1 : 0];
            Ref e;
            if (!strchr("[{ZUiuIlmLMhdD", d.b.noops(at))) {
                v.clear();
                break;
            }
            e.m = d.b.mark(at);
            e.at = at;
            at = d.b.skip(e);
            if (i && (d.b.noops(at) != ']' || at != end)) {
                v.clear();
            }
        }
        if (v.size() != tiles) {
            v.clear();
            d.b.each(data, h, [&](const std::string&, u64, Ref c) -> u64 {
                v.push_back(c.at - 1);
                return 0;
            });
        }
        if (v.size() != tiles) {
            fail("%llu chunks, not the %llu that _ArrayChunks_ gives", (unsigned long long)v.size(), (unsigned long long)tiles);
        }
        pl->at.swap(v);
    };
    auto number = [r, col, grid](const std::vector<u64>& sc) {
        u64 c = 0;
        for (size_t i = 0; i < r; i++) {
            const size_t k = col ? r - 1 - i : i;
            c = c * grid[k] + sc[k];
        }
        return c;
    };
    a->tile = [places, ff, number, pl, zp, r, cd, size, cpx, ft, fs, es, z, col](const std::vector<u64>& sc, Bytes & out) {
        places();
        Doc d(ff);
        const u64 c = number(sc);
        u64 at = pl->at[(size_t)c];
        Ref e;
        e.m = d.b.mark(at);
        e.at = at;
        e = d.real(e, item(zp, c));
        std::vector<u64> ext(r);
        for (size_t i = 0; i < r; i++) {
            ext[i] = std::min(cd[i], size[i] - sc[i] * cd[i]);
        }
        const u64 n = numel(ext);
        Bytes t;
        if (e.m == 'Z') {
            return false;
        }
        if (isNum(e.m)) {                           // one value for the whole tile
            d.b.need(e.at, width(e.m));
            const Bytes v = converted(*markType(e.m), d.b.p + e.at, cpx ? *ft->fields[0].type : ft->cls == T_ENUM ? *ft->base : *ft, 1);
            t.assign((size_t)(n * fs), 0);
            for (u64 i = 0; i < n; i++) {
                memcpy(&t[(size_t)(i * fs)], v.data(), es);
            }
        } else if (e.m == '[') {
            const Head g = d.b.head(e.at);
            if (!width(g.type)) {
                fail("chunk %llu is not data", (unsigned long long)c);
            }
            d.b.need(g.data, g.count * width(g.type));
            const u8* p = d.b.p + g.data;
            if (g.type == 'U' || g.type == 'B' || g.type == 'i') {
                t = z.decode(p, g.count, n * fs);
            } else if (g.count * width(g.type) == n * fs && (size_t)width(g.type) == es) {
                t.assign(p, p + n * fs);            // stored as it is
            } else {
                fail("chunk %llu is not data", (unsigned long long)c);
            }
            if (cpx) {
                t = joinPlanes(t.data(), n, es);
            }
        } else {
            fail("chunk %llu is not data, or is a link, which is not supported", (unsigned long long)c);
        }
        if (!col && ext == cd) {
            out.swap(t);
            return true;
        }
        out.assign((size_t)(numel(cd) * fs), 0);
        copyBox(t.data(), strides(ext, col), out.data(), strides(cd, false), ext, fs);
        return true;
    };
    const i64 want = es > 1 && (z.names[0] == "zstd" || z.names[0] == "zlib") ? z.shuffle : 1;
    a->native = !col && !z.big && z.names.size() == 1 && (z.names[0] == "zstd" || z.names[0] == "zlib")
                && (want == (i64)es || z.shuffle == 0 || z.shuffle == 1);
    a->places = [places, ff, r, tiles, pl, number, zp, grid, es](std::map<std::vector<u64>, Chunk>& o) {
        places();
        Doc d(ff);
        std::vector<u64> sc(r, 0);
        for (u64 k = 0; k < tiles; k++) {
            u64 at = pl->at[(size_t)number(sc)];
            Ref e;
            e.m = d.b.mark(at);
            e.at = at;
            e = d.real(e, item(zp, number(sc)));
            if (e.m != 'Z') {
                Chunk q;
                q.addr = e.at;
                q.size = d.b.skip(e) - e.at;
                q.mask = 2;
                if (e.m == '[') {
                    const Head g = d.b.head(e.at);
                    q.addr = g.data;
                    q.size = g.count * width(g.type);
                    q.mask = g.type == 'U' || g.type == 'B' || g.type == 'i' ? 0 : (size_t)width(g.type) == es ? 1 : 2;
                }
                o[sc] = q;
            }
            for (size_t i = r; i-- > 0;) {
                if (++sc[i] < grid[i]) {
                    break;
                }
                sc[i] = 0;
            }
        }
    };
    return a;
}

/* the dimensions an array can grow to */
JArrayP Doc::grown(JArrayP a, Fields& m) {
    const Ref c = setting(m, ":maxDims");
    if (!c.m || a->space.cls != 2) {
        return a;
    }
    JArrayP v = array(c, "", 8);
    if (v && v->space.npoints() == a->space.dims.size() && (v->type->cls == T_INT || v->type->cls == T_FLOAT)) {
        const Bytes raw = all(*v);
        std::vector<double> x(a->space.dims.size());
        Conv().run(*v->type, raw.data(), *nativeOf(mkfloat(8)), (u8*)x.data(), x.size());
        for (size_t i = 0; i < x.size(); i++) {
            a->space.maxdims[i] = x[i] > 9e15 ? UNDEF : std::max(a->space.dims[i], x[i] > 0 ? (u64)x[i] : 0);
        }
    }
    return a;
}

JArrayP Doc::annotated(Ref, const std::string& path, Fields& m, int depth) {
    std::string tn, s;
    auto has = [&](const char* k) {
        return m.find(k) != m.end();
    };
    const bool zip = has("_ArrayZipData_");
    if (!textOf(m["_ArrayType_"], tn) || !has("_ArraySize_") || (!zip && !has("_ArrayData_"))) {
        return JArrayP();
    }
    const char tm = nameMark(lower(tn));
    if (!tm || has("_ArrayShape_") || (has("_ArrayIsSparse_") && truth(m["_ArrayIsSparse_"]))) {
        return JArrayP();                           // shown as a group: its parts can be read
    }
    const Ref sr = m["_ArraySize_"];
    std::vector<u64> size = numbers(sr, "_ArraySize_");
    const u64 n = numel(size);
    bool scalar = size.empty() || (sr.m != '[' && n == 1);
    bool col = has("_ArrayOrder_") && textOf(m["_ArrayOrder_"], s) && !s.empty() && strchr("cCfF", s[0]);
    const bool cpx = has("_ArrayIsComplex_") && truth(m["_ArrayIsComplex_"]);
    const TypeP el = tm == 'T' ? boolType() : tm == 'C' ? mkint(1, false) : markType(tm);
    const TypeP ft = cpx ? pairType(el) : el;
    const size_t es = el->size;
    if (cpx && (tm == 'T' || tm == 'C')) {
        fail("complex numbers of type %s", tn.c_str());
    }
    const Ref data = zip ? m["_ArrayZipData_"] : m["_ArrayData_"];
    JArrayP a;

    if (zip) {
        Coding z;
        const Ref zt = m["_ArrayZipType_"];
        if (zt.m == '[') {
            b.each(zt, b.head(zt.at), [&](const std::string&, u64, Ref c) -> u64 {
                std::string q;
                if (!textOf(c, q)) {
                    fail("bad _ArrayZipType_");
                }
                z.names.push_back(lower(q));
                return 0;
            });
        } else if (textOf(zt, s)) {
            z.names.push_back(lower(s));
        }
        if (z.names.empty()) {
            fail("an array without _ArrayZipType_");
        }
        z.es = es;
        if (has("_ArrayShuffle_") && isInt(m["_ArrayShuffle_"].m)) {
            z.shuffle = b.intAt(m["_ArrayShuffle_"].at, m["_ArrayShuffle_"].m);
        }
        if (z.shuffle > 1024) {
            fail("bad _ArrayShuffle_");
        }
        z.big = has("_ArrayZipEndian_") && textOf(m["_ArrayZipEndian_"], s) && lower(s) == "big";
        const u64 per = has("_ArrayChunks_") ? numbers(m["_ArrayChunks_"], "_ArrayChunks_").size() : 0;
        const bool grows = setting(m, ":maxDims").m != 0;
        if ((per > 1 || (per == 1 && size.size() == 1 && !cpx)) && (n || grows) && !scalar && data.m == '[' && !b.head(data.at).type) {
            a = chunks(z, size, col, cpx, ft, es, data, m, path, grows);
        } else {
            a.reset(new JArray());
            a->type = ft;
            a->space = shapeOf(size, scalar);
            a->stored = b.skip(data) - data.at;
            const u64 piece = per ? numbers(m["_ArrayChunks_"], "_ArrayChunks_")[0] : 0, total = n * (cpx ? 2 : 1);
            const std::string zp = member(path, "_ArrayZipData_");
            File* ff = f;
            if (per && !piece) {
                fail("bad _ArrayChunks_");
            }
            a->make = [ff, z, per, piece, total, data, zp, es, n, cpx, col, size, ft]() {
                Doc d(ff);
                Bytes t;
                u64 done = 0;
                auto take = [&](Ref e, u64 cnt) {
                    u64 at = e.at, len = 0;
                    if (e.m == 'S') {
                        len = d.b.size(at);
                    } else if (e.m == '[') {
                        const Head g = d.b.head(e.at);
                        if (width(g.type) != 1) {
                            fail("_ArrayZipData_ is not bytes");
                        }
                        at = g.data;
                        len = g.count;
                    } else if (e.m == 'Z' && per) {
                        t.resize(t.size() + (size_t)(cnt * es), 0);
                        return;
                    } else {
                        fail("_ArrayZipData_ is not bytes");
                    }
                    d.b.need(at, len);
                    Bytes o = z.decode(d.b.p + at, len, cnt * es);
                    if (t.empty()) {
                        t.swap(o);
                    } else {
                        t.insert(t.end(), o.begin(), o.end());
                    }
                };
                if (!per) {
                    take(data, total);
                } else {
                    const Head g = d.b.head(data.at);
                    if (data.m != '[' || g.type) {
                        fail("_ArrayZipData_ is not a list of chunks");
                    }
                    d.b.each(data, g, [&](const std::string&, u64 i, Ref c) -> u64 {
                        if (done >= total) {
                            fail("more chunks than _ArrayChunks_ gives");
                        }
                        const u64 cnt = std::min(piece, total - done);
                        take(d.real(c, item(zp, i)), cnt);
                        done += cnt;
                        return 0;
                    });
                    if (done != total) {
                        fail("fewer chunks than _ArrayChunks_ gives");
                    }
                }
                if (cpx) {
                    t = joinPlanes(t.data(), n, es);
                }
                return col && size.size() > 1 ? toRows(t.data(), size, true, ft->size) : t;
            };
        }
        const Ref lv = setting(m, ":zipLevel");
        const u64 level = isInt(lv.m) ? b.intAt(lv.at, lv.m) : UNDEF;       // 0: the chunks were not meant to be compressed
        for (size_t i = 0; i < z.names.size() && (level || z.shuffle > 1); i++) {
            Filter q;
            q.flags = 0;
            q.name = z.names[i];
            q.id = q.name == "zlib" || q.name == "gzip" ? 1 : q.name == "zstd" ? 32015 : 0;
            if (q.id == 1) {
                q.name = "deflate";
                q.cd.push_back(level && level <= 9 ? (u32)level : 6);
            } else if (q.id && level && level <= 22) {
                q.cd.push_back((u32)level);
            }
            if (q.id && a->chunked) {
                if (z.shuffle > 1) {
                    Filter h;
                    h.id = 2;
                    h.flags = 0;
                    h.name = "shuffle";
                    h.cd.push_back((u32)z.shuffle);
                    a->filters.push_back(h);
                }
                a->filters.push_back(q);
            }
        }
    } else {
        const Head h = data.m == '[' ? b.head(data.at) : Head();
        const u64 want = n * (cpx ? 2 : 1);
        if (data.m == '[' && width(h.type)) {
            if (h.count != want) {
                fail("_ArrayData_ has %llu elements, not %llu", (unsigned long long)h.count, (unsigned long long)want);
            }
            const TypeP pt = h.type == 'C' ? mkint(1, false) : markType(h.type);
            const bool pairs = cpx && h.dims.size() == 2 && h.col && h.dims[0] == 2;
            if (!cpx && h.dims.size() > 1) {
                col = h.col;                        // the payload says so itself
            }
            const bool as = pt->size == es && (same(*pt, *el) || (el->cls == T_ENUM && pt->size == 1));
            if (as && (!cpx || pairs)) {
                a = inFile(ft, size, scalar, col, h.data);
            } else {
                a.reset(new JArray());
                a->type = ft;
                a->space = shapeOf(size, scalar);
                a->stored = want * pt->size;
                b.need(h.data, a->stored);
                const u8* p = b.p + h.data;
                a->make = [as, p, want, es, pt, el, cpx, pairs, n, col, size, ft]() {
                    Bytes t = as ? Bytes(p, p + want * es) : converted(*pt, p, el->cls == T_ENUM ? *el->base : *el, want);
                    if (cpx && !pairs) {
                        t = joinPlanes(t.data(), n, es);
                    }
                    return col && size.size() > 1 ? toRows(t.data(), size, true, ft->size) : t;
                };
            }
        } else {
            std::string tx;
            if (tm == 'C' && textOf(data, tx)) {
                return fromRows(mkstr(std::max<size_t>(1, tx.size()), false, 1, 1), shapeOf(size, true), Bytes(tx.begin(), tx.end()));
            }
            JArrayP v = array(data, member(path, "_ArrayData_"), depth + 1);
            if (!v || v->space.npoints() != want || (v->type->cls != T_INT && v->type->cls != T_FLOAT && v->type->cls != T_ENUM)) {
                fail("_ArrayData_ does not hold %llu numbers", (unsigned long long)want);
            }
            Bytes t = all(*v);
            t = converted(v->type->cls == T_ENUM ? *v->type->base : *v->type, t.data(), el->cls == T_ENUM ? *el->base : *el, want);
            if (cpx) {
                t = joinPlanes(t.data(), n, es);
            }
            if (col && size.size() > 1) {
                t = toRows(t.data(), size, true, ft->size);
            }
            a = fromRows(ft, shapeOf(size, scalar), t);
        }
    }
    if (tm == 'C') {                                // text: a row of characters is one string
        std::vector<u64> d = size;
        const u64 len = d.empty() ? 1 : d.back();
        if (!d.empty()) {
            d.pop_back();
        }
        const u64 rows = numel(d);
        const Ref sh = setting(m, ":shape"), ty = setting(m, ":type");
        bool one = rows == 1;
        if (sh.m == '[') {
            const std::vector<u64> q = numbers(sh, ":shape");
            if (numel(q) == rows) {
                d = q;
                one = false;
            }
        }
        if (one && ty.m && textOf(ty, s) && s == "string" && a->addr != UNDEF) {
            Bytes id(16);
            putId(id.data(), len, a->addr, len);
            return fromRows(textType(), shapeOf(std::vector<u64>(), true), id);
        }
        const Bytes t = all(*a);
        Bytes o((size_t)(rows * std::max<u64>(1, len)), 0);
        for (u64 i = 0; i < rows && len; i++) {
            memcpy(&o[(size_t)(i * len)], &t[(size_t)(i * len)], (size_t)len);
        }
        return grown(fromRows(mkstr((size_t)std::max<u64>(1, len), false, 1, 1), shapeOf(d, one), o), m);
    }
    grown(a, m);
    auto inf = m.find("_DataInfo_");
    if (inf != m.end() && inf->second.m == '{') {
        b.each(inf->second, b.head(inf->second.at), [&](const std::string & k, u64, Ref c) -> u64 {
            if (k == ":default" && isNum(c.m) && !cpx) {
                b.need(c.at, width(c.m));
                a->fill = converted(*markType(c.m), b.p + c.at, el->cls == T_ENUM ? *el->base : *el, 1);
            } else if (k == ":default" && cpx && c.m == '[') {      // real and imaginary part
                const Head h = b.head(c.at);
                if (isNum(h.type) && h.count == 2) {
                    b.need(h.data, 2 * width(h.type));
                    a->fill = converted(*markType(h.type), b.p + h.data, *el, 2);
                }
            }
            return 0;
        });
    }
    return a;
}

JArrayP Doc::array(Ref r, const std::string& path, int depth) {
    if (depth > 8) {
        fail("JData: nested too deeply");
    }
    if (isNum(r.m) || r.m == 'B') {
        return inFile(markType(r.m), std::vector<u64>(), true, false, r.at);
    }
    u64 at = r.at;
    Bytes one;
    switch (r.m) {
        case 'T':
        case 'F':
            return fromRows(boolType(), shapeOf(std::vector<u64>(), true), Bytes(1, r.m == 'T'));
        case 'Z': {
            JArrayP a = fromRows(mkfloat(8), Shape(), Bytes());
            a->space.cls = 0;
            a->space.sel = SEL_NONE;
            return a;
        }
        case 'C':
        case 'S':
        case 'H': {
            const u64 k = r.m == 'C' ? 1 : b.size(at);
            b.need(at, k);
            one.resize(16);
            putId(one.data(), k, at, k);
            JArrayP a = fromRows(textType(), shapeOf(std::vector<u64>(), true), one);
            a->stored = k;
            return a;
        }
        case 'E': {
            const u64 id = b.size(at), k = b.size(at);
            b.need(at, k);
            TypeP t;
            if ((id == 8 && k == 8) || (id == 9 && k == 16)) {
                t = pairType(mkfloat((int)k / 2));
            } else {
                t.reset(new Type());
                t->cls = T_OPAQUE;
                t->size = (size_t)std::max<u64>(1, k);
                t->tag = "BJData extension " + std::to_string((unsigned long long)id);
                if (!k) {
                    return fromRows(t, shapeOf(std::vector<u64>(), true), Bytes(1, 0));
                }
            }
            return inFile(t, std::vector<u64>(), true, false, at);
        }
        default:
            break;
    }
    const Head h = b.head(r.at);
    if (h.type == '{') {
        return records(r, h);
    }
    if (r.m == '[') {
        if (width(h.type)) {
            b.need(h.data, 0);
            if (h.type == 'C' && h.dims.size() == 1 && h.count) {        // a text
                return inFile(mkstr((size_t)h.count, false, 1, 1), std::vector<u64>(), true, false, h.data);
            }
            return inFile(markType(h.type), h.dims, false, h.col, h.data);
        }
        return list(r, h, depth);
    }
    bool note = false, en = false;                  // an object: only an annotation is an array
    Ref tab;
    b.each(r, h, [&](const std::string & k, u64, Ref c) -> u64 {
        note = note || k == "_ArrayType_";
        en = en || k == "_EnumValue_";
        if (k == "_TableRecords_") {
            tab = c;
        }
        return 0;
    });
    if (!note && !en && tab.m != '[') {
        return JArrayP();
    }
    Fields m = fields(r, path);
    if (!note && !en) {
        const Ref rec = m["_TableRecords_"];
        const Head g = b.head(rec.at);
        if (rec.m != '[' || g.type != '{') {
            return JArrayP();
        }
        JArrayP a = records(rec, g);
        const Ref sh = setting(m, ":shape");
        if (sh.m == '[' && numbers(sh, ":shape").empty() && a->space.npoints() == 1) {
            a->space = shapeOf(std::vector<u64>(), true);
        }
        return grown(a, m);
    }
    if (note) {
        return annotated(r, path, m, depth);
    }
    return m.count("_EnumKey_") ? enumeration(m["_EnumKey_"], m["_EnumValue_"], path, m, depth) : JArrayP();
}

/* ---------------------------------------------------------------- nodes */
struct Target {                                     // what a _DataLink_ names
    std::string file, path;
    bool hard = false, ok = false;
};
static Target linkTarget(Doc& d, Ref r) {
    Target t;
    std::string u, kind;
    const Head h = d.b.head(r.at);
    if (h.type) {
        return t;
    }
    d.b.each(r, h, [&](const std::string & k, u64, Ref c) -> u64 {
        if (k != "_DataLink_") {
            return 0;
        }
        if (c.m == '{') {
            Fields m = d.fields(c, "");
            if (m.count("URI")) {
                t.ok = d.textOf(m["URI"], u);
            }
            if (m.count("LinkType") && d.textOf(m["LinkType"], kind)) {
                t.hard = kind == "hard";
            }
        } else {
            t.ok = d.textOf(c, u);
        }
        return 0;
    });
    if (!t.ok) {
        return t;
    }
    const size_t k = u.size() && u[0] == '$' ? 0 : u.find(":$");
    if (k == std::string::npos) {
        if (u[0] == '#') {
            t.path = u;
        } else {
            t.file = u;
            t.path = "$";
        }
    } else {
        t.file = u.substr(0, k);
        t.path = u.substr(k ? k + 1 : 0);
    }
    return t;
}
static std::string h5path(const std::string& p) {
    std::vector<std::string> s;
    if (!steps(p, s)) {
        return p;                                   // names nothing here: a link that leads nowhere
    }
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        o += "/" + linkName(s[i]);
    }
    return o.empty() ? "/" : o;
}
/* the value at a path, through containers and replaced values only */
static bool locate(Doc& d, const std::string& path, Ref& r, std::string& canon) {
    std::vector<std::string> s;
    if (!steps(path, s)) {
        return false;
    }
    r = d.j.doc;
    canon = "$";
    for (size_t i = 0; i < s.size(); i++) {
        if (r.m != '{' && r.m != '[') {
            return false;
        }
        const Head h = d.b.head(r.at);
        if (h.type == '{') {
            return false;
        }
        Ref c0;
        std::string p0;
        d.b.each(r, h, [&](const std::string & k, u64 n, Ref c) -> u64 {
            if (r.m == '{' ? k == s[i] : std::to_string((unsigned long long)n) == s[i]) {
                c0 = c;
                p0 = r.m == '{' ? member(canon, k) : item(canon, n);
            }
            return 0;
        });
        if (!c0.m) {
            return false;
        }
        canon = p0;
        r = d.real(c0, canon);
    }
    return true;
}

static bool attrOf(Doc& d, Ref c, const std::string& p, Attr& a) {      // false: no HDF5 form, a text stands for it
    a.cset = 1;
    JArrayP v = d.array(c, p);
    if (!v) {
        return false;
    }
    a.type = v->type;
    a.shape = v->space;
    a.shape.maxdims = a.shape.dims;
    a.data = d.all(*v);
    return true;
}
static void attributes(Doc& d, Ref info, const std::string& path, Node& n) {
    const std::string base = member(path, "_DataInfo_");
    i64 order = 0;
    std::map<char, Bytes> num;                      // the type of each kind of number, as a message has it
    d.b.each(info, d.b.head(info.at), [&](const std::string & k, u64, Ref c) -> u64 {
        if (k == "_DataReplaces_" || k.empty() || k[0] == ':') {
            return 0;
        }
        if (c.m && strchr("iUIulmLMhdD", c.m)) {    // a plain number: what encodeAttr would make of it
            Bytes& t = num[c.m];
            const size_t w = (size_t)width(c.m);
            if (t.empty()) {
                Wr tw;
                encodeType(tw, *markType(c.m));
                t = tw.b;
            }
            d.b.need(c.at, w);
            const size_t ns = k.size() + 1;
            if (ns < 65536) {
                Bytes v(9 + ns + t.size() + 4 + w, 0);
                v[0] = 3;
                putle(&v[2], ns, 2);
                putle(&v[4], t.size(), 2);
                v[6] = 4;
                v[8] = 1;
                memcpy(&v[9], k.data(), k.size());
                memcpy(&v[9 + ns], t.data(), t.size());
                v[9 + ns + t.size()] = 2;
                memcpy(&v[13 + ns + t.size()], d.b.p + c.at, w);
                n.add(M_ATTR, v);
                n.msgs.back().corder = (u16)order++;
                return 0;
            }
        }
        const std::string p = member(base, k);
        c = d.real(c, p);
        Attr a;
        a.name = k;
        if (!attrOf(d, c, p, a)) {                  // a structure: its JSON text
            std::string s;
            d.json(c, s);
            std::lock_guard<std::mutex> lk(d.j.mtx);
            d.j.heap.push_back(Bytes(s.begin(), s.end()));
            a.type = textType();
            a.shape.cls = 1;
            a.data.resize(16);
            putId(a.data.data(), s.size(), kHeap | (d.j.heap.size() - 1), s.size());
        }
        n.add(M_ATTR, encodeAttr(a));
        n.msgs.back().corder = (u16)order++;
        return 0;
    });
}

NodeP jdNode(File* f, u64 addr) {
    Doc d(f);
    Ref r;
    std::string path;
    bool wrap = false;
    if (addr == 0 && f->root == 0) {
        wrap = true;                                // the document is not an object: a group around it
    } else {
        std::lock_guard<std::mutex> lk(d.j.mtx);
        auto it = d.j.info.find(addr);
        if (it == d.j.info.end()) {
            fail("invalid object address");
        }
        r.at = addr;
        r.m = it->second.m;
        path = it->second.path;
    }
    NodeP n(new Node(f, addr));
    n->ver = 2;
    Ref info;
    auto note = [&](Ref c, const std::string & p) {
        std::lock_guard<std::mutex> lk(d.j.mtx);
        JFile::Info& i = d.j.info[c.at];
        i.m = c.m;
        i.path = p;
    };
    JArrayP a;
    if (!wrap && !(addr == f->root && r.m == '{')) {
        a = d.array(r, path);
    }
    if (a) {
        n->jd = a;
        n->add(M_LAYOUT, Bytes());                  // only says what the node is: see jdLoad
        n->add(M_AINFO, encodeAinfo());
        if (r.m == '{') {
            const Head h = d.b.head(r.at);
            if (!h.type) {
                Fields m = d.fields(r, path);
                if (m.count("_DataInfo_")) {
                    info = m["_DataInfo_"];
                }
            }
        }
    } else {
        makeGroup(*n, 3);
        std::vector<Link>& v = n->lcache;
        std::map<std::string, size_t> at;
        auto add = [&](const std::string & name, const std::string & p, Ref c) {
            c = d.real(c, p);
            Link l;
            l.name = name;
            l.cset = 1;
            Target t;
            if (c.m == '{') {
                bool is = false;
                u64 q = d.b.head(c.at).data;
                const Head h = d.b.head(c.at);
                if (!h.type && !(h.counted && !h.count) && d.b.noops(q) != '}') {
                    is = d.b.text(q) == "_DataLink_";
                }
                if (is) {
                    t = linkTarget(d, c);
                }
            }
            if (t.ok) {
                Ref to;
                std::string canon;
                if (t.hard && t.file.empty() && locate(d, t.path, to, canon)) {
                    l.addr = to.at;
                    note(to, canon);
                } else if (t.file.empty()) {
                    l.kind = 1;
                    l.target = h5path(t.path);
                } else {
                    l.kind = 64;
                    l.extfile = t.file;
                    l.target = h5path(t.path);
                }
            } else {
                l.addr = c.at;
                note(c, p);
            }
            auto it = at.find(name);
            if (it != at.end()) {
                l.corder = v[it->second].corder;
                v[it->second] = l;                  // the same name twice: the last one counts
                return;
            }
            l.corder = (i64)v.size();
            at[name] = v.size();
            v.push_back(l);
        };
        if (wrap) {
            add("data", "$", d.j.doc);
        } else {
            d.b.each(r, d.b.head(r.at), [&](const std::string & k, u64 i, Ref c) -> u64 {
                if (r.m == '[') {
                    add(std::to_string((unsigned long long)i), item(path, i), c);
                } else if (k == "_DataInfo_") {
                    info = c;
                } else {
                    add(linkName(k), member(path, k), c);
                }
                return 0;
            });
        }
        if (f->rw) {                                // it may get others
            setLinks(*n, v);
        }
        std::sort(v.begin(), v.end(), [](const Link & x, const Link & y) {
            return x.name < y.name;
        });
        n->lcached = true;
    }
    if (info.m) {
        info = d.real(info, member(path, "_DataInfo_"));
        if (info.m == '{') {
            attributes(d, info, path, *n);
        }
    }
    n->dirty = false;
    f->nodes[addr] = n;
    return n;
}

/* ---- what the writer needs of an object that was changed ---- */
static Ref refAt(File* f, u64 addr, std::string& path) {
    JFile& j = *f->jd;
    std::lock_guard<std::mutex> lk(j.mtx);
    auto it = j.info.find(addr);
    if (it == j.info.end()) {
        fail("invalid object address");
    }
    Ref r;
    r.at = addr;
    r.m = it->second.m;
    path = it->second.path;
    return r;
}
u64 jdEnd(File* f, u64 addr) {
    std::string p;
    const Ref r = refAt(f, addr, p);
    return Bj(*f->jd).skip(r);
}
bool originals(File* f, u64 addr, std::map<std::string, Original>& o) {
    std::string p;
    const Ref r = refAt(f, addr, p);
    const Bj b(*f->jd);
    u64 start = 0;
    b.each(r, b.head(r.at), [&](const std::string & k, u64 i, Ref c) {
        Original x;
        x.key = start;
        x.at = c.at;
        x.end = b.skip(c);
        o[r.m == '[' ? std::to_string((unsigned long long)i) : linkName(k)] = x;
        return x.end;
    }, nullptr, &start);
    return r.m == '[';
}
void originalAttrs(File* f, u64 addr, std::vector<OriginalAttr>& o) {
    std::string p;
    const Ref r = refAt(f, addr, p);
    Doc d(f);
    if (r.m != '{' || d.b.head(r.at).type) {
        return;
    }
    d.b.each(r, d.b.head(r.at), [&](const std::string & k, u64, Ref c) -> u64 {
        if (k != "_DataInfo_") {
            return 0;
        }
        const std::string q = member(p, k);
        c = d.real(c, q);
        u64 start = 0;
        if (c.m == '{') {
            d.b.each(c, d.b.head(c.at), [&](const std::string & n, u64, Ref v) {
                OriginalAttr x;
                x.name = n;
                x.key = start;
                x.end = d.b.skip(v);
                x.setting = n == "_DataReplaces_" || n.empty() || n[0] == ':';
                if (!x.setting) {
                    x.a.name = n;
                    v = d.real(v, member(q, n));
                    x.json = !attrOf(d, v, member(q, n), x.a);
                    if (x.json) {
                        d.json(v, x.text);
                    }
                }
                o.push_back(x);
                return x.end;
            }, nullptr, &start);
        }
        return 0;
    });
}
bool sameAttr(File* f, const Attr& now, const OriginalAttr& was) {
    if (!was.json) {
        return same(*now.type, *was.a.type) && now.shape.cls == was.a.shape.cls && now.shape.dims == was.a.shape.dims && now.data == was.a.data;
    }
    if (now.type->cls != T_STRING || !now.type->vstr || now.shape.cls != 1 || now.data.size() != 16) {
        return false;
    }
    const Bytes t = f->gget(getle(&now.data[4], 8), (u32)getle(&now.data[12], 4));
    return t == Bytes(was.text.begin(), was.text.end());
}

const u8* jdHeap(File* f, u64 at, u32 n, Bytes& own) {
    if (f->jw && at >= JD_MEM && !(at & kHeap)) {
        const u8* p = jdMem(f, at, n);
        if (!p) {
            fail("text not found");
        }
        return p;
    }
    if (!f->jd) {
        fail("text not found");
    }
    JFile& j = *f->jd;
    if (at & kHeap) {
        std::lock_guard<std::mutex> lk(j.mtx);
        const u64 k = at & ~kHeap;
        if (k >= j.heap.size()) {
            fail("text not found");
        }
        own = j.heap[(size_t)k];
        return own.data();
    }
    if (at > j.n || n > j.n - at) {
        fail("truncated BJData");
    }
    return j.p + at;
}
Bytes jdAll(File* f, JArray& a) {
    return Doc(f).all(a);
}

void jdLoad(Dataset& d) {
    JArray& a = *d.node->jd;
    d.ftype = a.type;
    d.space = a.space;
    d.filters = a.filters;
    d.fill = a.fill;
    d.fillset = !a.fill.empty();
    if (std::count(d.fill.begin(), d.fill.end(), 0) == (std::ptrdiff_t)d.fill.size()) {
        d.fill.clear();
    }
    d.st.addr = a.addr;
    d.st.size = a.stored;
    d.st.cls = a.tile ? 2 : a.make ? 0 : 1;
    d.st.cdims = a.cdims;
}
void jdReady(Dataset& d) {
    JArray& a = *d.node->jd;
    std::lock_guard<std::mutex> lk(d.mtx);
    if (a.make && !a.made) {
        d.st.inl = a.make();
        a.made = true;
    }
}

/* ---------------------------------------------------------------- files */
/* BJData and JSON both open with a bracket: BJData has a marker after it, JSON a quote, a number or
 * white space */
static bool looksBinary(const u8* p, size_t n) {
    size_t i = 0;
    while (i < n && p[i] == 'N') {
        i++;
    }
    bool any = false;
    for (; i < n && (p[i] == '[' || p[i] == '{'); i++) {
        any = true;
        if (p[i] == '{') {
            i++;
            break;
        }
    }
    return any && i < n && strchr("$#UiuIlmLMhdDBCSHETFZN}]", p[i]) && p[i];
}
bool isJData(const std::string& path) {
    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp) {
        return false;
    }
    u8 b[64];
    const size_t n = fread(b, 1, sizeof(b), fp);
    fclose(fp);
    return looksBinary(b, n);
}

bool jdOpen(File* f) {
    std::shared_ptr<JFile> j(new JFile());
    j->n = f->fileSize();
    u8 b[64];
    const size_t k = (size_t)std::min<u64>(sizeof(b), j->n);
    f->read(0, b, k);
    if (!looksBinary(b, k)) {
        return false;
    }
    if (f->map) {
        j->p = f->map;
        j->n = f->mapsz;
    } else {
        j->own.resize((size_t)j->n);
        f->read(0, j->own.data(), j->own.size());
        j->p = j->own.data();
    }
    const Bj bj(*j);
    u64 at = 0;
    bj.nextRoot(at, j->doc);
    if (j->doc.m == '[') {                          // a JSON-Mmap table before the document?
        const Head h = bj.head(at);
        bool table = false;
        u64 q = h.data;
        if (!h.type && bj.noops(q) == '[') {
            q++;
            if (bj.noops(q) == 'S') {
                q++;
                const std::string s = bj.text(q);
                table = s.compare(0, 4, "Mmap") == 0 || s == "ReferenceFileBytes" || s[0] == '$';
            }
        }
        if (table) {
            u64 e = bj.skip(j->doc);
            Ref next;
            if (bj.nextRoot(e, next)) {
                j->doc = next;
            }
        }
    }
    f->jd = j;
    f->so = f->sl = 8;
    f->eof = f->eofSaved = j->n;
    const bool group = j->doc.m == '{' && bj.head(j->doc.at).type != '{';
    f->root = group ? j->doc.at : 0;
    if (group) {
        j->info[j->doc.at] = JFile::Info{j->doc.m, "$"};
        f->node(f->root);                           // the document is read once, so damage shows here
    }
    return true;
}

} // namespace nh5
#endif
