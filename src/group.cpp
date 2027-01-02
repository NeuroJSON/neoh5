/*
 * NeoH5 - groups, links and attributes
 *
 * Reads all three generations of group storage (symbol-table B-tree + local
 * heap, compact link messages, dense fractal heap + v2 B-tree) and the two
 * generations of attribute storage (compact, dense).  Every modification
 * first normalizes the object to compact storage, which HDF5 >= 1.8 accepts
 * regardless of the number of links/attributes.
 *
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "nh5.hpp"
#include "jdata.hpp"
#include <cstdlib>
#include <algorithm>

namespace nh5 {

/* ---------------------------------------------------------------- v2 B-tree */
struct BT2 {
    File* f;
    u32 nodesz;
    u16 recsz, depth;
    u64 root;
    u16 rootn;
    int maxnrec_sz;
    std::vector<int> cumsz;
    BT2(File* f_, u64 a) : f(f_) {
        Bytes t;
        const u8* p = f->view(a, 18 + f->so + f->sl, t);
        Rd r = f->rd(p, 18 + f->so + f->sl);
        r.sig("BTHD");
        r.u1();
        r.u1();
        nodesz = r.u4();
        recsz = r.u2();
        depth = r.u2();
        r.skip(2);
        root = r.addr();
        rootn = r.u2();
        std::vector<u64> maxn(depth + 1), cum(depth + 1);
        cumsz.assign(depth + 1, 0);
        maxn[0] = (nodesz - 10) / recsz;
        cum[0] = maxn[0];
        maxnrec_sz = log2floor(maxn[0]) / 8 + 1;
        for (int u = 1; u <= depth; u++) {
            u64 ps = f->so + maxnrec_sz + (u > 1 ? cumsz[u - 1] : 0);
            maxn[u] = (nodesz - (10 + ps)) / (recsz + ps);
            cum[u] = (maxn[u] + 1) * cum[u - 1] + maxn[u];
            cumsz[u] = log2floor(cum[u]) / 8 + 1;
        }
    }
    void walk(u64 a, u64 n, int d, const std::function<void(const u8*, size_t)>& cb) {
        if (a == UNDEF || n == 0) {
            if (d == 0 || a == UNDEF) {
                return;
            }
        }
        Bytes t;
        const u8* p = f->view(a, nodesz, t);
        Rd r = f->rd(p, nodesz);
        r.sig(d == 0 ? "BTLF" : "BTIN");
        r.skip(2);
        const u8* recs = r.p;
        r.skip(n * recsz);
        if (d == 0) {
            for (u64 i = 0; i < n; i++) {
                cb(recs + i * recsz, recsz);
            }
            return;
        }
        for (u64 i = 0; i <= n; i++) {
            u64 ca = r.addr();
            u64 cn = r.u(maxnrec_sz);
            if (d > 1) {
                r.u(cumsz[d - 1]);
            }
            walk(ca, cn, d - 1, cb);
            if (i < n) {
                cb(recs + i * recsz, recsz);
            }
        }
    }
};

void bt2Iterate(File* f, u64 hdr, const std::function<void(const u8*, size_t)>& cb) {
    if (hdr == UNDEF) {
        return;
    }
    BT2 b(f, hdr);
    if (b.root != UNDEF) {
        b.walk(b.root, b.rootn, b.depth, cb);
    }
}

/* ---------------------------------------------------------------- fractal heap */
struct FHeap {
    File* f;
    u64 addr;
    u16 idlen, filtlen;
    u8 flags;
    u32 maxman;
    u64 hugebt;
    u16 width, maxbits, startrows, currows;
    u64 start, maxdirect, root;
    int offb, lenb, maxdrows;
    FHeap(File* f_, u64 a) : f(f_), addr(a) {
        Bytes t;
        size_t n = 4 + 1 + 2 + 2 + 1 + 4 + 12 * f->sl + 3 * f->so + 2 + 2 + 2 + 2;
        const u8* p = f->view(a, n, t);
        Rd r = f->rd(p, n);
        r.sig("FRHP");
        r.u1();
        idlen = r.u2();
        filtlen = r.u2();
        flags = r.u1();
        maxman = r.u4();
        r.len();
        hugebt = r.addr();
        r.len();
        r.addr();
        for (int i = 0; i < 8; i++) {
            r.len();
        }
        width = r.u2();
        start = r.len();
        maxdirect = r.len();
        maxbits = r.u2();
        startrows = r.u2();
        root = r.addr();
        currows = r.u2();
        offb = (maxbits + 7) / 8;
        lenb = std::min<int>((log2floor(maxdirect) + 7) / 8, log2floor(maxman) / 8 + 1);
        maxdrows = log2floor(maxdirect) - log2floor(start) + 2;
        if (!width || !start || (start >> 48) || !maxdirect || !maxman || offb < 1 || offb > 8 || lenb > 8 || currows > 64) {
            fail("bad fractal heap header");
        }
    }
    u64 rowsize(int r) const {
        return r == 0 ? start : start << (r - 1);
    }
    Bytes dblock(u64 a, u64 sz, u64 off, u64 len) {
        Bytes t;
        const u8* p = f->view(a, sz, t);
        if (memcmp(p, "FHDB", 4)) {
            fail("bad fractal heap direct block");
        }
        if (off > sz || len > sz - off) {
            fail("fractal heap object out of range");
        }
        return Bytes(p + off, p + off + len);
    }
    Bytes managed(u64 off, u64 len) {
        if (filtlen) {
            fail("filtered fractal heaps are not supported");
        }
        if (currows == 0) {
            return dblock(root, start, off, len);
        }
        u64 ia = root, boff = 0;
        int nrows = currows;
        for (;;) {
            size_t esz = f->so;
            size_t hdr = 4 + 1 + f->so + offb;
            Bytes t;
            size_t nent = memsz((u64)nrows * width);
            const u8* p = f->view(ia, hdr + nent * esz + 4, t);
            if (memcmp(p, "FHIB", 4)) {
                fail("bad fractal heap indirect block");
            }
            u64 rel = off - boff, acc = 0;
            int r = 0;
            for (; r < nrows; r++) {
                u64 rs = rowsize(r) * width;
                if (rel < acc + rs) {
                    break;
                }
                acc += rs;
            }
            if (r >= nrows) {
                fail("fractal heap offset out of range");
            }
            u64 bs = rowsize(r);
            u64 col = (rel - acc) / bs;
            u64 ca = getle(p + hdr + (r * width + col) * esz, f->so);
            u64 cboff = boff + acc + col * bs;
            if (r < maxdrows) {
                return dblock(ca, bs, off - cboff, len);
            }
            ia = ca;
            boff = cboff;
            nrows = log2floor(bs) - log2floor(start * width) + 1;
        }
    }
    Bytes get(const u8* id, size_t n) {
        if (!n) {
            fail("bad fractal heap identifier");
        }
        int type = (id[0] >> 4) & 3;
        if (type == 0) {
            if (n < memsz(1 + offb + lenb)) {
                fail("bad fractal heap identifier");
            }
            u64 off = getle(id + 1, offb), len = getle(id + 1 + offb, lenb);
            return managed(off, len);
        }
        if (type == 2) {
            if (idlen <= 18) {
                size_t l = (id[0] & 15) + 1;
                if (l > n - 1) {
                    fail("bad fractal heap identifier");
                }
                return Bytes(id + 1, id + 1 + l);
            }
            size_t l = n < 2 ? n : (((id[0] & 15) << 8) | id[1]) + 1;
            if (l + 2 > n) {
                fail("bad fractal heap identifier");
            }
            return Bytes(id + 2, id + 2 + l);
        }
        // huge object
        if (!filtlen && n >= memsz(1 + f->so + f->sl)) {
            u64 a = getle(id + 1, f->so), l = getle(id + 1 + f->so, f->sl);
            if (l > f->fileSize()) {
                fail("huge heap object is larger than the file");
            }
            Bytes b(memsz(l));
            f->read(a, b.data(), l);
            return b;
        }
        u64 hid = getle(id + 1, std::min<size_t>(n - 1, 8));
        Bytes out;
        bt2Iterate(f, hugebt, [&](const u8 * rec, size_t rl) {
            if (rl <= memsz(f->so + f->sl)) {
                fail("bad record of a huge heap object");
            }
            u64 a = getle(rec, f->so), l = getle(rec + f->so, f->sl);
            u64 rid = getle(rec + f->so + f->sl, std::min<size_t>(rl - f->so - f->sl, 8));
            if (rid == hid && out.empty()) {
                if (l > f->fileSize()) {
                    fail("huge heap object is larger than the file");
                }
                out.resize(memsz(l));
                f->read(a, out.data(), l);
            }
        });
        return out;
    }
};

Bytes fheapGet(File* f, u64 hdr, const u8* id, size_t idlen) {
    FHeap h(f, hdr);
    return h.get(id, idlen);
}
Bytes sharedGet(File* f, u16 type, const u8* id, size_t idlen) {
    for (size_t i = 0; i < f->shared.size() && type < 16; i++)      // the bit of a type is its number in object headers
        if (((f->shared[i].first >> type) & 1) && f->shared[i].second != UNDEF) {
            return fheapGet(f, f->shared[i].second, id, idlen);
        }
    fail("a shared header message (type %d) is missing from the file's table", type);
}
Bytes sharedMsg(File* f, u16 type, const Bytes& raw) {
    Rd r = f->rd(raw.data(), raw.size());
    const int ver = r.u1(), kind = r.u1();
    if (ver == 3 && kind == 1) {
        r.need(8);
        return sharedGet(f, type, r.p, 8);
    }
    if (ver == 1) {
        r.skip(6);
    }
    Hops guard;
    NodeP n = f->node(r.addr());
    Msg* m = n->find(type);
    if (!m) {
        fail("a shared header message (type %d) is missing from its object", type);
    }
    return m->data;
}
/* ---------------------------------------------------------------- links */
Link decodeLink(const Bytes& raw, File* f) {
    Rd r = f->rd(raw.data(), raw.size());
    Link l;
    r.u1();
    u8 fl = r.u1();
    if (fl & 8) {
        l.kind = r.u1();
    }
    if (fl & 4) {
        l.corder = (i64)r.u8_();
    }
    if (fl & 16) {
        l.cset = r.u1();
    }
    u64 nl = r.u(1 << (fl & 3));
    l.name = r.str(memsz(nl));
    if (l.kind == 0) {
        l.addr = r.addr();
    } else if (l.kind == 1) {
        u16 n = r.u2();
        l.target = r.str(n);
    } else if (l.kind == 64) {
        u16 n = r.u2();
        Rd e(r.p, n);
        e.u1();
        l.extfile = e.cstr();
        l.target = e.cstr();
    }
    return l;
}

Bytes encodeLink(const Link& l) {
    Wr w;
    size_t n = l.name.size();
    int code = n < 256 ? 0 : (n < 65536 ? 1 : 2);
    u8 fl = (u8)code | (l.kind ? 8 : 0) | (l.corder >= 0 ? 4 : 0) | (l.cset ? 16 : 0);
    w.u1(1);
    w.u1(fl);
    if (l.kind) {
        w.u1(l.kind);
    }
    if (l.corder >= 0) {
        w.u8_((u64)l.corder);
    }
    if (l.cset) {
        w.u1(l.cset);
    }
    w.u(n, 1 << code);
    w.raw(l.name);
    if (l.kind == 0) {
        w.addr(l.addr);
    } else if (l.kind == 1) {
        w.u2(l.target.size());
        w.raw(l.target);
    } else {
        w.u2(1 + l.extfile.size() + 1 + l.target.size() + 1);
        w.u1(0);
        w.raw(l.extfile);
        w.u1(0);
        w.raw(l.target);
        w.u1(0);
    }
    return w.b;
}

/* old-style groups: v1 B-tree (type 0) + local heap + symbol nodes */
struct LHeap {
    Bytes data;
    LHeap(File* f, u64 a) {
        Bytes t;
        const u8* p = f->view(a, 8 + 2 * f->sl + f->so, t);
        Rd r = f->rd(p, 8 + 2 * f->sl + f->so);
        r.sig("HEAP");
        r.skip(4);
        u64 sz = r.len();
        r.len();
        u64 da = r.addr();
        if (sz > std::max<u64>(f->fileSize(), f->base + f->eof)) {
            fail("local heap is larger than the file");
        }
        data.resize(memsz(sz));
        f->read(da, data.data(), sz);
    }
    std::string at(u64 off) const {
        if (off >= data.size()) {
            fail("local heap offset out of range");
        }
        const char* s = (const char*)&data[memsz(off)];
        return std::string(s, strnlen(s, data.size() - memsz(off)));
    }
};

static void stabWalk(File* f, u64 a, const LHeap& h, std::vector<Link>& out, int guard = 0) {
    if (a == UNDEF || guard > 64) {
        return;
    }
    Bytes t;
    const u8* p = f->view(a, 8 + 2 * f->so, t);
    Rd r = f->rd(p, 8 + 2 * f->so);
    if (!memcmp(p, "SNOD", 4)) {
        r.skip(6);
        u16 n = r.u2();
        size_t es = 2 * f->so + 24;
        Bytes t2;
        const u8* q = f->view(a + 8, n * es, t2);
        for (u16 i = 0; i < n; i++) {
            Rd e = f->rd(q + i * es, es);
            Link l;
            u64 no = e.addr();
            l.addr = e.addr();
            u32 ct = e.u4();
            e.skip(4);
            l.name = h.at(no);
            if (ct == 2) {
                u32 lo = e.u4();
                l.kind = 1;
                l.target = h.at(lo);
                l.addr = UNDEF;
            }
            out.push_back(l);
        }
        return;
    }
    r.sig("TREE");
    u8 type = r.u1();
    u8 lvl = r.u1();
    u16 n = r.u2();
    (void)lvl;
    if (type != 0) {
        fail("unexpected B-tree type in group");
    }
    size_t sz = 8 + 2 * f->so + n * (f->sl + f->so) + f->sl;
    Bytes t2;
    const u8* q = f->view(a, sz, t2);
    Rd e = f->rd(q + 8 + 2 * f->so, sz - 8 - 2 * f->so);
    for (u16 i = 0; i < n; i++) {
        e.len();
        u64 c = e.addr();
        stabWalk(f, c, h, out, guard + 1);
    }
}

static std::vector<Link> rawLinks(Node& g) {
    std::vector<Link> v;
    File* f = g.f;
    if (Msg* m = g.find(M_STAB)) {
        Rd r = f->rd(m->data.data(), m->data.size());
        u64 bt = r.addr(), hp = r.addr();
        LHeap h(f, hp);
        stabWalk(f, bt, h, v);
        return v;
    }
    if (Msg* m = g.find(M_LINFO)) {
        Rd r = f->rd(m->data.data(), m->data.size());
        r.u1();
        u8 fl = r.u1();
        if (fl & 1) {
            r.u8_();
        }
        u64 fh = r.addr(), nb = r.addr();
        if (fh != UNDEF && nb != UNDEF) {
            FHeap heap(f, fh);
            bt2Iterate(f, nb, [&](const u8 * rec, size_t rl) {
                Bytes o = heap.get(rec + 4, rl - 4);
                v.push_back(decodeLink(o, f));
            });
            return v;
        }
    }
    for (size_t i = 0; i < g.msgs.size(); i++)
        if (g.msgs[i].type == M_LINK) {
            v.push_back(decodeLink(g.msgs[i].data, f));
        }
    return v;
}

std::vector<Link> storedLinks(Node& g) {
    return rawLinks(g);
}

std::vector<Link> listLinks(Node& g) {
    if (!g.lcached) {
        g.lcache = rawLinks(g);
        std::sort(g.lcache.begin(), g.lcache.end(), [](const Link & a, const Link & b) {
            return a.name < b.name;
        });
        g.lcached = true;
    }
    return g.lcache;
}

bool findLink(Node& g, const std::string& name, Link& out) {
    if (!g.lcached) {
        listLinks(g);
    }
    std::vector<Link>::const_iterator it = std::lower_bound(g.lcache.begin(), g.lcache.end(), name,
    [](const Link & a, const std::string & n) {
        return a.name < n;
    });
    if (it != g.lcache.end() && it->name == name) {
        out = *it;
        return true;
    }
    return false;
}

/* order: bit 0 creation order tracked, bit 1 indexed; next: the number of the next link */
static Bytes encodeLinfo(int order, i64 next) {
    Wr w;
    w.u1(0);
    w.u1(order & 3);
    if (order & 1) {
        w.u8_((u64)next);
    }
    w.addr(UNDEF);
    w.addr(UNDEF);
    if (order & 2) {
        w.addr(UNDEF);
    }
    return w.b;
}

Bytes encodeAinfo(int order, u64 next) {
    Wr w;
    w.u1(0);
    w.u1(order & 3);
    if (order & 1) {
        w.u2(next);
    }
    w.addr(UNDEF);
    w.addr(UNDEF);
    if (order & 2) {
        w.addr(UNDEF);
    }
    return w.b;
}

void orderAttrs(Node& o, int order) {
    if (order & 1) {
        o.oflags |= (order & 3) << 2;
        o.find(M_AINFO)->data = encodeAinfo(order);
    }
}

void makeGroup(Node& n, int order) {
    n.add(M_LINFO, encodeLinfo(order, 0));
    Bytes gi(2, 0);
    n.add(M_GINFO, gi);
    if (n.ver > 1) {
        n.add(M_AINFO, encodeAinfo());
    }
    n.lcached = false;
}

void setLinks(Node& g, const std::vector<Link>& v) {
    g.find(M_LINFO)->data = encodeLinfo(3, (i64)v.size());
    for (const Link& l : v) {
        g.add(M_LINK, encodeLink(l));
    }
}

/* convert any group to compact new-style storage */
static void compactGroup(Node& g, int& order, i64& next) {
    order = 0;
    next = 0;
    File* f = g.f;
    Msg* li = g.find(M_LINFO);
    if (li) {
        Rd r = f->rd(li->data.data(), li->data.size());
        r.u1();
        u8 fl = r.u1();
        order = fl & 3;
        if (order & 1) {
            next = (i64)r.u8_();
        }
        u64 fh = r.addr();
        if (fh == UNDEF) {
            return;    // already compact
        }
    }
    std::vector<Link> v = rawLinks(g);
    if (g.find(M_STAB)) {
        g.drop(M_STAB);
        if (g.addr == f->root) {
            f->sbdirty = true;
        }
    }
    g.drop(M_LINFO);
    g.drop(M_LINK);
    for (size_t i = 0; i < v.size(); i++) {
        next = std::max(next, v[i].corder + 1);
    }
    std::vector<Msg> keep = g.msgs;
    g.msgs.clear();
    g.aok = false;
    g.add(M_LINFO, encodeLinfo(order, next));
    if (!g.find(M_GINFO)) {
        bool has = false;
        for (size_t i = 0; i < keep.size(); i++) {
            has |= keep[i].type == M_GINFO;
        }
        if (!has) {
            g.add(M_GINFO, Bytes(2, 0));
        }
    }
    for (size_t i = 0; i < keep.size(); i++) {
        g.msgs.push_back(keep[i]);
    }
    for (size_t i = 0; i < v.size(); i++) {
        g.add(M_LINK, encodeLink(v[i]));
    }
    g.dirty = true;
}

/* a file opened read-only refuses a change at once, not only when it is written */
static void writable(const Node& n) {
    if (!n.f->rw) {
        fail("file is read-only");
    }
}
void addLink(Node& g, const Link& l0) {
    writable(g);
    Link dummy;
    if (findLink(g, l0.name, dummy)) {
        fail("link '%s' already exists", l0.name.c_str());
    }
    if (l0.name.empty() || l0.name.find('/') != std::string::npos) {
        fail("invalid link name '%s'", l0.name.c_str());
    }
    int order;
    i64 next;
    compactGroup(g, order, next);
    Link l = l0;
    if (order & 1) {
        l.corder = next;
        Msg* li = g.find(M_LINFO);
        li->data = encodeLinfo(order, next + 1);
    } else {
        l.corder = -1;
    }
    g.add(M_LINK, encodeLink(l));
    if (g.lcached) {
        /* the sorted list kept up to date: one insertion, not a new listing and sort of
           every link at the next lookup (adding n links was O(n^2 log n)) */
        size_t lo = 0, hi = g.lcache.size();
        while (lo < hi) {       // binary search for the first name not before the new one
            size_t mid = lo + (hi - lo) / 2;
            if (g.lcache[mid].name.compare(l.name) < 0) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        g.lcache.insert(g.lcache.begin() + (std::ptrdiff_t)lo, l);
    }
    if (l.kind == 0) {          // one more hard link to an existing object
        NodeP t = g.f->node(l.addr);
        if (t->fresh) {
            t->fresh = false;
        } else {
            t->setRefs(t->refs() + 1);
        }
    }
}

bool delLink(Node& g, const std::string& name) {
    writable(g);
    Link dummy;
    if (!findLink(g, name, dummy)) {
        return false;
    }
    if (dummy.kind == 0) {
        NodeP t = g.f->node(dummy.addr);
        u32 r = t->refs();
        if (r > 1) {
            t->setRefs(r - 1);
        }
    }
    int order;
    i64 next;
    compactGroup(g, order, next);
    for (size_t i = 0; i < g.msgs.size(); i++)
        if (g.msgs[i].type == M_LINK && decodeLink(g.msgs[i].data, g.f).name == name) {
            g.msgs.erase(g.msgs.begin() + i);
            g.aok = false;
            break;
        }
    g.dirty = true;
    g.lcached = false;
    return true;
}

/* ---------------------------------------------------------------- attributes */
Attr decodeAttr(const Bytes& raw, File* f) {
    Rd r = f->rd(raw.data(), raw.size());
    Attr a;
    int ver = r.u1();
    u8 fl = r.u1();
    u16 ns = r.u2(), ts = r.u2(), ss = r.u2();
    if (ver == 3) {
        a.cset = r.u1();
    }
    auto take = [&](size_t n) {
        size_t m = ver == 1 ? (n + 7) / 8 * 8 : n;
        r.need(m);
        const u8* p = r.p;
        r.skip(m);
        return p;
    };
    const u8* const nb = take(ns), *const tb = take(ts), *const sb = take(ss);
    if (ns) {
        a.name.assign((const char*)nb, strnlen((const char*)nb, ns));
    }
    if (fl & 1) {
        a.type = decodeTypeMsg(Bytes(tb, tb + ts), 2, f);
    } else {
        Rd t = f->rd(tb, ts);
        a.type = decodeType(t, f);
    }
    if (!(fl & 2) && ss >= 4 && sb[0] == 2 && !sb[1] && !sb[3]) {     // a single value
        a.shape.cls = 1;
    } else {
        a.shape = decodeShape((fl & 2) ? sharedMsg(f, M_SPACE, Bytes(sb, sb + ss)) : Bytes(sb, sb + ss), f->sl);
    }
    /* the values are stored in the message itself: a size beyond it is a corrupt message */
    const u64 np = a.shape.npoints(), es = a.type->size;

    if (es && np > (u64)r.left() / es) {
        fail("attribute data is larger than its message");
    }

    size_t need = memsz(np * es);
    a.data.assign(r.p, r.p + need);
    return a;
}

static Bytes sharedRef(u64 addr) {
    Wr w;
    w.u1(3);
    w.u1(2);
    w.addr(addr);
    return w.b;
}

Bytes encodeAttr(const Attr& a) {
    Wr tw, w;
    bool shared = a.type->named != UNDEF;
    Bytes tb;
    if (shared) {
        tb = sharedRef(a.type->named);
    } else {
        encodeType(tw, *a.type);
        tb = tw.b;
    }
    Bytes sb = encodeShape(a.shape);
    w.u1(3);
    w.u1(shared ? 1 : 0);
    w.u2(a.name.size() + 1);
    w.u2(tb.size());
    w.u2(sb.size());
    w.u1(a.cset);
    w.raw(a.name);
    w.u1(0);
    w.raw(tb.data(), tb.size());
    w.raw(sb.data(), sb.size());
    w.raw(a.data.data(), a.data.size());
    return w.b;
}

/* whether an object keeps the order in which its attributes were created */
static bool attrOrder(Node& o) {
    const Msg* m = o.find(M_AINFO);
    return m && m->data.size() > 1 && (m->data[1] & 1);
}

static std::vector<Attr> rawAttrs(Node& o, bool& dense) {
    std::vector<Attr> v;
    File* f = o.f;
    dense = false;
    for (size_t i = 0; i < o.msgs.size(); i++)
        if (o.msgs[i].type == M_ATTR) {
            v.push_back(decodeAttr(o.msgs[i].data, f));
            v.back().corder = o.msgs[i].corder;
        }
    if (Msg* m = o.find(M_AINFO)) {
        Rd r = f->rd(m->data.data(), m->data.size());
        r.u1();
        u8 fl = r.u1();
        if (fl & 1) {
            r.u2();
        }
        u64 fh = r.addr(), nb = r.addr();
        if (fh != UNDEF && nb != UNDEF) {
            dense = true;
            FHeap heap(f, fh);
            std::vector<Attr> d;
            bt2Iterate(f, nb, [&](const u8 * rec, size_t) {
                Bytes ob = (rec[8] & 2) ? sharedGet(f, M_ATTR, rec, 8) : heap.get(rec, 8);
                d.push_back(decodeAttr(ob, f));
                d.back().corder = (i64)getle(rec + 9, 4);
            });
            std::sort(d.begin(), d.end(), [](const Attr & a, const Attr & b) {
                return a.corder < b.corder;
            });
            v.insert(v.end(), d.begin(), d.end());
        }
    }
    return v;
}

/* whether an attribute message has this name, read from its header without decoding it */
static bool attrNamed(const Bytes& d, const std::string& name) {
    if (d.size() < 8) {
        return false;
    }
    size_t ns = (size_t)getle(&d[2], 2), off = d[0] == 3 ? 9 : 8;
    return ns && off + ns <= d.size() && name.size() + 1 == ns && !memcmp(&d[off], name.data(), name.size());
}

/* whether the attributes live in dense storage (a fractal heap and a name index) */
static bool denseAttrs(Node& o) {
    Msg* m = o.find(M_AINFO);
    if (!m) {
        return false;
    }
    Rd r = o.f->rd(m->data.data(), m->data.size());
    r.u1();
    u8 fl = r.u1();
    if (fl & 1) {
        r.u2();
    }
    u64 fh = r.addr(), nb = r.addr();
    return fh != UNDEF && nb != UNDEF;
}

std::vector<Attr> listAttrs(Node& o) {
    bool dense;
    return rawAttrs(o, dense);
}

/* the place of an attribute among the messages, or UNDEF. Every change of msgs clears aok. */
static size_t attrPlace(Node& o, const std::string& name) {
    if (o.msgs.size() > 16) {
        if (!o.aok) {
            o.aidx.clear();
            for (size_t i = 0; i < o.msgs.size(); i++) {
                const Bytes& d = o.msgs[i].data;
                if (o.msgs[i].type == M_ATTR && d.size() >= 8) {
                    const size_t ns = memsz(getle(&d[2], 2)), off = d[0] == 3 ? 9 : 8;
                    if (ns && off + ns <= d.size()) {
                        o.aidx.insert(std::make_pair(std::string((const char*)&d[off], ns - 1), i));
                    }
                }
            }
            o.aok = true;
        }
        const auto it = o.aidx.find(name);
        return it == o.aidx.end() ? (size_t)UNDEF : it->second;
    }
    for (size_t i = 0; i < o.msgs.size(); i++) {
        if (o.msgs[i].type == M_ATTR && attrNamed(o.msgs[i].data, name)) {
            return i;
        }
    }
    return (size_t)UNDEF;
}
bool findAttr(Node& o, const std::string& name, Attr& out) {
    const size_t at = attrPlace(o, name);
    if (at != (size_t)UNDEF) {
        out = decodeAttr(o.msgs[at].data, o.f);
        out.corder = o.msgs[at].corder;
        return true;
    }
    if (denseAttrs(o)) {
        std::vector<Attr> v = listAttrs(o);
        for (size_t i = 0; i < v.size(); i++)
            if (v[i].name == name) {
                out = v[i];
                return true;
            }
    }
    return false;
}

/* the largest attribute kept as a header message, whose size field has 16 bits */
static const size_t kMaxAttrMsg = 65000;

bool attrsTooLarge(const Node& o) {
    for (size_t i = 0; i < o.msgs.size(); i++)
        if (o.msgs[i].type == M_ATTR && o.msgs[i].data.size() > kMaxAttrMsg) {
            return true;
        }
    return false;
}

/* a version 2 B-tree whose records all sit in the root leaf; recs are in key order */
static u64 writeBT2Leaf(File* f, int type, size_t recsz, const std::vector<Bytes>& recs) {
    size_t nodesz = 512;
    while (nodesz < 10 + recs.size() * recsz) {
        nodesz *= 2;
    }
    u64 root = f->alloc(nodesz);
    Wr l = f->wr();
    l.sig("BTLF");
    l.u1(0);
    l.u1(type);
    for (size_t i = 0; i < recs.size(); i++) {
        l.raw(recs[i].data(), recs[i].size());
    }
    l.cksum();
    l.zeros(nodesz - l.size());
    f->write(root, l.b.data(), l.size(), true);
    Wr h = f->wr();
    h.sig("BTHD");
    h.u1(0);
    h.u1(type);
    h.u4(nodesz);
    h.u2(recsz);
    h.u2(0);                  // depth
    h.u1(100);                // split and merge percentages
    h.u1(40);
    h.addr(root);
    h.u2(recs.size());
    h.len(recs.size());
    h.cksum();
    u64 a = f->alloc(h.size());
    f->write(a, h.b.data(), h.size(), true);
    return a;
}

/* Dense attribute storage: a fractal heap that holds every attribute as a "huge" object of its
 * own, found through the heap's B-tree, and the B-tree of attribute names. The attributes stay in
 * o.msgs as messages; what is returned is the header with the storage's address in their place. */
std::vector<Msg> denseAttrMsgs(Node& o) {
    File* f = o.f;
    const int IDLEN = 8;
    std::vector<Msg> out;
    std::vector<Bytes> huge;
    struct Name {
        u32 hash;
        std::string name;
        Bytes rec;
    };
    std::vector<Name> names;
    std::map<std::string, std::pair<u64, u64> > used;
    u64 total = 0;
    size_t info = (size_t) - 1;
    for (size_t i = 0; i < o.msgs.size(); i++) {
        const Msg& m = o.msgs[i];
        if (m.type == M_AINFO) {
            info = out.size();
        }
        if (m.type != M_ATTR) {
            out.push_back(m);
            continue;
        }
        Name n;
        n.name = decodeAttr(m.data, f).name;
        n.hash = lookup3(n.name.data(), n.name.size());
        std::pair<u64, u64> at(UNDEF, 0);
        auto old = o.spilled.find(n.name);
        if (old != o.spilled.end() && old->second.second >= m.data.size()) {
            at = old->second;      // written before through this handle: the same place again
        } else {
            at = std::make_pair(f->alloc(m.data.size()), (u64)m.data.size());
        }
        f->write(at.first, m.data.data(), m.data.size(), true);
        used[n.name] = at;
        total += m.data.size();
        Wr h = f->wr();
        h.addr(at.first);
        h.len(m.data.size());
        h.len(huge.size() + 1);    // object numbers start at 1
        huge.push_back(h.b);
        Wr r;
        r.u1(1 << 4);              // heap id: a huge object, by number
        r.u(huge.size(), IDLEN - 1);
        r.u1(0);
        r.u4(m.corder);
        r.u4(n.hash);
        n.rec = r.b;
        names.push_back(n);
    }
    if (info == (size_t) - 1) {
        fail("attribute information message missing");
    }
    o.spilled.swap(used);
    std::sort(names.begin(), names.end(), [](const Name & a, const Name & b) {
        return a.hash != b.hash ? a.hash < b.hash : a.name < b.name;
    });
    std::vector<Bytes> nrec;
    for (size_t i = 0; i < names.size(); i++) {
        nrec.push_back(names[i].rec);
    }
    Wr h = f->wr();
    h.sig("FRHP");
    h.u1(0);
    h.u2(IDLEN);
    h.u2(0);                       // no filters
    h.u1(2);                       // direct blocks carry checksums
    h.u4(4096);                    // largest managed object
    h.len(huge.size());            // last huge object number given out
    h.addr(writeBT2Leaf(f, 1, f->so + 2 * f->sl, huge));
    h.len(0);                      // managed space: free, its manager, total, allocated, iterator, objects
    h.addr(UNDEF);
    for (int i = 0; i < 4; i++) {
        h.len(0);
    }
    h.len(total);                  // huge objects: bytes and number
    h.len(huge.size());
    h.len(0);                      // tiny objects: bytes and number
    h.len(0);
    h.u2(4);                       // doubling table: width, first and largest direct block, heap bits, rows
    h.len(1024);
    h.len(65536);
    h.u2(40);
    h.u2(1);
    h.addr(UNDEF);
    h.u2(0);
    h.cksum();
    u64 heap = f->alloc(h.size());
    f->write(heap, h.b.data(), h.size(), true);
    Rd r = f->rd(out[info].data.data(), out[info].data.size());
    r.u1();
    u8 fl = r.u1();
    Wr w = f->wr();
    w.u1(0);
    w.u1(fl & 1);
    if (fl & 1) {
        w.u2(r.u2());
    }
    w.addr(heap);
    w.addr(writeBT2Leaf(f, 8, IDLEN + 1 + 4 + 4, nrec));
    out[info].data = w.b;
    return out;
}

static void compactAttrs(Node& o) {
    if (!denseAttrs(o)) {
        return;
    }
    bool dense;
    std::vector<Attr> v = rawAttrs(o, dense);
    if (!dense) {
        return;
    }
    Msg* m = o.find(M_AINFO);
    Rd r = o.f->rd(m->data.data(), m->data.size());
    r.u1();
    u8 fl = r.u1();
    Wr w;
    w.u1(0);
    w.u1(fl & 1);
    if (fl & 1) {
        w.u2(r.u2());
    }
    w.addr(UNDEF);
    w.addr(UNDEF);
    m->data = w.b;
    o.drop(M_ATTR);
    for (size_t i = 0; i < v.size(); i++) {
        o.add(M_ATTR, encodeAttr(v[i]));
        o.msgs.back().corder = (u16)(v[i].corder < 0 ? 0 : v[i].corder);
    }
    o.dirty = true;
}

/* A named type counts the datasets and attributes that use it beside its links: without that,
 * deleting one of them elsewhere would also delete the type. */
void countType(File* f, const TypeP& t, int change) {
    if (t->named == UNDEF || t->nfile != f) {
        return;
    }
    NodeP n = f->node(t->named);
    const u32 refs = n->refs();
    if (change > 0 || refs > 1) {
        n->setRefs(refs + change);
    }
}

void putAttr(Node& o, const Attr& a) {
    writable(o);
    if (o.f->jw) {
        jdCheckAttr(o, a);
    }
    Bytes enc = encodeAttr(a);
    if (enc.size() > kMaxAttrMsg && o.ver == 1) {
        fail("attribute '%s' (%zu bytes) is too large for an object in the format before HDF5 1.8", a.name.c_str(), enc.size());
    }
    compactAttrs(o);
    if (o.ver > 1 && !o.find(M_AINFO)) {    // libhdf5 counts v2-header attributes via this message
        o.add(M_AINFO, encodeAinfo());
    }
    const size_t at = attrPlace(o, a.name);
    if (at != (size_t)UNDEF) {
        countType(o.f, a.type, 1);
        countType(o.f, decodeAttr(o.msgs[at].data, o.f).type, -1);
        o.msgs[at].data = enc;
        o.dirty = true;
        return;
    }
    i64 next = attrOrder(o) ? (i64)getle(&o.find(M_AINFO)->data[2], 2) : 0;
    for (size_t i = 0; i < o.msgs.size(); i++) {
        if (o.msgs[i].type == M_ATTR) {
            next = std::max<i64>(next, o.msgs[i].corder + 1);
        }
    }
    const bool indexed = o.aok;
    o.add(M_ATTR, enc);
    if (indexed) {
        o.aidx[a.name] = o.msgs.size() - 1;
        o.aok = true;
    }
    countType(o.f, a.type, 1);
    o.msgs.back().corder = (u16)next;
    if (attrOrder(o)) {                 // the number of the next one
        putle(&o.find(M_AINFO)->data[2], (u64)(next + 1), 2);
    }
}

bool delAttr(Node& o, const std::string& name) {
    writable(o);
    compactAttrs(o);
    for (size_t i = 0; i < o.msgs.size(); i++)
        if (o.msgs[i].type == M_ATTR && attrNamed(o.msgs[i].data, name)) {
            countType(o.f, decodeAttr(o.msgs[i].data, o.f).type, -1);
            o.msgs.erase(o.msgs.begin() + i);
            o.aok = false;
            o.dirty = true;
            return true;
        }
    return false;
}

/* ---------------------------------------------------------------- path walk */
static bool isAbsolute(const std::string& p) {
    return !p.empty() && (p[0] == '/' || p[0] == '\\' || (p.size() > 1 && p[1] == ':'));
}

/* the file that another one names: in the directories of prefix, then that of the naming file,
 * then as given; an absolute name as given, then by its last part in those places */
FileP findLinked(File* f, const std::string& given, const std::string& prefix) {
    std::vector<std::string> dirs, tries;
#ifdef _WIN32
    const char* const seps = "/\\", listsep = ';';
#else
    const char* const seps = "/";
    const char listsep = ':';
#endif
    for (std::string s = prefix; !s.empty();) {
        size_t k = s.find(listsep);
        if (k != 0) {
            dirs.push_back(s.substr(0, k) + "/");
        }
        s = k == std::string::npos ? "" : s.substr(k + 1);
    }
    size_t k = f->path.find_last_of(seps);
    dirs.push_back(k == std::string::npos ? "" : f->path.substr(0, k + 1));
    std::string name = given;
    if (isAbsolute(name)) {
        tries.push_back(name);
        name = name.substr(name.find_last_of(seps) + 1);
    }
    for (size_t i = 0; i < dirs.size(); i++) {
        tries.push_back(dirs[i] + name);
    }
    tries.push_back(name);
    for (size_t i = 0; i < tries.size(); i++) {
        if (!canOpen(tries[i])) {
            continue;
        }
        if (f->rw) {              // as the file with the link was opened, if the target allows it
            try {
                return openFile(tries[i], true);
            } catch (Error&) {
            }
        }
        return openFile(tries[i], false);
    }
    return FileP();
}

static FileP openLinked(File* f, const Link& l) {
    const char* env = getenv("HDF5_EXT_PREFIX");
    FileP t = findLinked(f, l.extfile, env ? env : "");
    if (!t) {
        fail("external link '%s': cannot find the file '%s'", l.name.c_str(), l.extfile.c_str());
    }
    return t;
}

NodeP walk(File* f, NodeP from, const std::string& path, bool follow, Link* last) {
    struct Hold {
        FileP file;
        NodeP node;
    };
    FileP other;              // the file that external links led to
    NodeP cur = (path.size() && path[0] == '/') ? f->node(f->root) : from;
    size_t i = 0;
    std::string p = path;
    while (i < p.size()) {
        while (i < p.size() && p[i] == '/') {
            i++;
        }
        if (i >= p.size()) {
            break;
        }
        size_t j = p.find('/', i);
        if (j == std::string::npos) {
            j = p.size();
        }
        std::string comp = p.substr(i, j - i);
        i = j;
        if (comp == ".") {
            continue;
        }
        Link l;
        if (cur->kind() != N_GROUP || !findLink(*cur, comp, l)) {
            fail("object '%s' doesn't exist", path.c_str());
        }
        bool islast = p.find_first_not_of('/', i) == std::string::npos;
        if (islast && last) {
            *last = l;
        }
        if (l.kind == 0) {
            cur = f->node(l.addr);
        } else if (l.kind == 1) {
            if (islast && !follow) {
                return NodeP();
            }
            Hops guard;
            NodeP base = cur;
            cur = walk(f, base, l.target, true, nullptr);
            if (cur->f != f) {
                f = cur->f;
                other = f->shared_from_this();
            }
        } else {
            if (islast && !follow) {
                return NodeP();
            }
            Hops guard;
            FileP t = openLinked(f, l);
            cur = walk(t.get(), t->node(t->root), l.target, true, nullptr);
            other = cur->f == t.get() ? t : cur->f->shared_from_this();
            f = other.get();
        }
    }
    if (other) {              // the node's owner keeps its file, too
        std::shared_ptr<Hold> h(new Hold{other, cur});
        return NodeP(h, cur.get());
    }
    return cur;
}

} // namespace nh5
