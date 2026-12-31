/*
 * NeoH5 - shapes (dataspaces) and selections
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "nh5.hpp"
#include <algorithm>

namespace nh5 {

u64 Shape::npoints() const {
    if (cls == 0) {
        return 0;
    }
    u64 n = 1;
    for (size_t i = 0; i < dims.size(); i++) {
        n *= dims[i];
    }
    return n;
}

static bool singleSlab(const Shape& s) {
    return s.sel == SEL_HYPER && s.slabs.size() == 1;
}

u64 Shape::nselected() const {
    switch (sel) {
        case SEL_NONE:
            return 0;
        case SEL_ALL:
            return npoints();
        case SEL_POINTS:
            return pts.size() / (dims.empty() ? 1 : dims.size());
        case SEL_RUNS: {
            u64 n = 0;
            for (size_t i = 0; i < lens.size(); i++) {
                n += lens[i];
            }
            return n;
        }
        default:
            break;
    }
    if (cls == 0) {
        return 0;
    }
    if (singleSlab(*this)) {
        u64 n = 1;
        for (size_t i = 0; i < dims.size(); i++) {
            if (slabs[0].count[i] == UNDEF || slabs[0].block[i] == UNDEF) {
                return UNDEF;
            }
            n *= slabs[0].count[i] * slabs[0].block[i];
        }
        return n;
    }
    u64 n = 0;
    rows([&](const u64*, u64 l) {
        n += l;
    });
    return n;
}

bool Shape::box(std::vector<u64>& start, std::vector<u64>& count) const {
    int r = rank();
    start.assign(r, 0);
    count = dims;
    if (cls == 0 || sel == SEL_NONE) {
        return false;
    }
    if (sel == SEL_ALL) {
        return true;
    }
    if (sel == SEL_POINTS) {
        if (pts.size() != (size_t)std::max(r, 1)) {
            return false;
        }
        for (int i = 0; i < r; i++) {
            start[i] = pts[i];
            count[i] = 1;
        }
        return true;
    }
    if (!singleSlab(*this)) {
        return false;
    }
    const Slab& s = slabs[0];
    for (int i = 0; i < r; i++) {
        if (s.count[i] > 1 && s.stride[i] != s.block[i]) {
            return false;
        }
        start[i] = s.start[i];
        count[i] = s.count[i] * s.block[i];
    }
    for (size_t i = 0; i < offset.size() && i < (size_t)r; i++) {
        start[i] += offset[i];
    }
    return true;
}

bool Shape::bounds(std::vector<u64>& lo, std::vector<u64>& hi) const {
    int r = rank();
    lo.assign(r, UNDEF);
    hi.assign(r, 0);
    bool any = false;
    rows([&](const u64 * c, u64 l) {
        any = true;
        for (int i = 0; i < r; i++) {
            u64 e = c[i] + (i == r - 1 ? l - 1 : 0);
            lo[i] = std::min(lo[i], c[i]);
            hi[i] = std::max(hi[i], e);
        }
    });
    return any;
}

static inline bool inSlab(const Slab& s, int d, u64 x) {
    if (x < s.start[d]) {
        return false;
    }
    u64 o = x - s.start[d];
    return (o / s.stride[d]) < s.count[d] && (o % s.stride[d]) < s.block[d];
}

static bool fold(const std::vector<Slab>& sl, const std::vector<char>& m) {
    bool r = false;
    for (size_t j = 0; j < sl.size(); j++) {
        bool x = m[j] != 0;
        switch (sl[j].op) {
            case OP_SET:
                r = x;
                break;
            case OP_OR:
                r = r || x;
                break;
            case OP_AND:
                r = r && x;
                break;
            case OP_XOR:
                r = r != x;
                break;
            case OP_NOTB:
                r = r && !x;
                break;
            case OP_NOTA:
                r = !r && x;
                break;
            default:
                r = r || x;
        }
    }
    return r;
}

struct Part {
    const Shape& s;
    const std::function<void(const u64*, u64)>& cb;
    std::vector<u64> c;
    void rec(int d, const std::vector<char>& act) {
        int r = s.rank();
        const std::vector<Slab>& sl = s.slabs;
        std::vector<u64> bd;
        bd.push_back(0);
        bd.push_back(s.dims[d]);
        for (size_t j = 0; j < sl.size(); j++) {
            if (!act[j]) {
                continue;
            }
            const Slab& b = sl[j];
            if (b.stride[d] == b.block[d] || b.count[d] == 1) {
                bd.push_back(b.start[d]);
                bd.push_back(b.start[d] + (b.count[d] - 1) * b.stride[d] + b.block[d]);
            } else
                for (u64 i = 0; i < b.count[d]; i++) {
                    bd.push_back(b.start[d] + i * b.stride[d]);
                    bd.push_back(b.start[d] + i * b.stride[d] + b.block[d]);
                }
        }
        std::sort(bd.begin(), bd.end());
        bd.erase(std::unique(bd.begin(), bd.end()), bd.end());
        std::vector<char> a2(sl.size());
        u64 runlo = 0, runlen = 0;
        for (size_t k = 0; k + 1 < bd.size(); k++) {
            u64 lo = bd[k], hi = std::min(bd[k + 1], s.dims[d]);
            if (lo >= s.dims[d]) {
                break;
            }
            bool anyact = false;
            for (size_t j = 0; j < sl.size(); j++) {
                a2[j] = act[j] && inSlab(sl[j], d, lo);
                anyact |= a2[j] != 0;
            }
            if (d == r - 1) {
                if (anyact && fold(sl, a2)) {
                    if (runlen && runlo + runlen == lo) {
                        runlen += hi - lo;
                    } else {
                        if (runlen) {
                            c[d] = runlo;
                            cb(c.data(), runlen);
                        }
                        runlo = lo;
                        runlen = hi - lo;
                    }
                }
            } else if (anyact) {
                for (u64 x = lo; x < hi; x++) {
                    c[d] = x;
                    rec(d + 1, a2);
                }
            }
        }
        if (d == r - 1 && runlen) {
            c[d] = runlo;
            cb(c.data(), runlen);
        }
    }
};

void Shape::rows(const std::function<void(const u64*, u64)>& cb0) const {
    if (cls == 0 || sel == SEL_NONE) {
        return;
    }
    int r = rank();
    std::function<void(const u64*, u64)> cbo;
    bool hasoff = false;
    for (size_t i = 0; i < offset.size(); i++) {
        hasoff |= offset[i] != 0;
    }
    std::vector<u64> oc(r);
    if (hasoff) {
        cbo = [&](const u64 * c, u64 l) {
            for (int i = 0; i < r; i++) {
                oc[i] = c[i] + offset[i];
            }
            cb0(oc.data(), l);
        };
    }
    const std::function<void(const u64*, u64)>& cb = hasoff ? cbo : cb0;
    if (r == 0) {             // scalar
        if (sel != SEL_NONE) {
            cb(nullptr, 1);
        }
        return;
    }
    if (npoints() == 0) {
        return;
    }
    std::vector<u64> c(r, 0);
    if (sel == SEL_ALL) {
        for (;;) {
            cb(c.data(), dims[r - 1]);
            int d = r - 2;
            for (; d >= 0; d--) {
                if (++c[d] < dims[d]) {
                    break;
                }
                c[d] = 0;
            }
            if (d < 0) {
                return;
            }
        }
    }
    if (sel == SEL_POINTS) {
        for (size_t i = 0; i + r <= pts.size(); i += r) {
            cb(&pts[i], 1);
        }
        return;
    }
    if (sel == SEL_RUNS) {
        for (size_t i = 0; i < lens.size(); i++) {
            cb(&pts[i * r], lens[i]);
        }
        return;
    }
    if (singleSlab(*this)) {
        const Slab& s = slabs[0];
        std::vector<u64> ci(r, 0), bi(r, 0);   // count / block index per dim
        bool contig = s.stride[r - 1] == s.block[r - 1] || s.count[r - 1] == 1;
        for (int i = 0; i < r; i++) {
            if (s.count[i] == 0 || s.block[i] == 0) {
                return;
            }
        }
        for (;;) {
            for (int i = 0; i < r - 1; i++) {
                c[i] = s.start[i] + ci[i] * s.stride[i] + bi[i];
            }
            if (contig) {
                c[r - 1] = s.start[r - 1];
                cb(c.data(), s.count[r - 1] * s.block[r - 1]);
            } else
                for (u64 k = 0; k < s.count[r - 1]; k++) {
                    c[r - 1] = s.start[r - 1] + k * s.stride[r - 1];
                    cb(c.data(), s.block[r - 1]);
                }
            int d = r - 2;
            for (; d >= 0; d--) {
                if (++bi[d] < s.block[d]) {
                    break;
                }
                bi[d] = 0;
                if (++ci[d] < s.count[d]) {
                    break;
                }
                ci[d] = 0;
            }
            if (d < 0) {
                return;
            }
        }
    }
    Part p = {*this, cb, std::vector<u64>(r, 0)};
    std::vector<char> act(slabs.size(), 1);
    p.rec(0, act);
}

/* ---------------------------------------------------------------- encoding */
Shape decodeShape(const Bytes& raw, int sl) {
    Shape s;
    Rd r(raw.data(), raw.size(), 8, sl);
    int ver = r.u1();
    int nd = r.u1();
    int fl = r.u1();
    if (ver == 1) {
        r.skip(5);
        s.cls = nd == 0 ? 1 : 2;
    } else {
        int t = r.u1();
        s.cls = t == 0 ? 1 : (t == 1 ? 2 : 0);
    }
    for (int i = 0; i < nd; i++) {
        s.dims.push_back(r.len());
    }
    if (fl & 1) {
        for (int i = 0; i < nd; i++) {
            s.maxdims.push_back(r.len());
        }
    } else {
        s.maxdims = s.dims;
    }
    s.sel = s.cls == 0 ? SEL_NONE : SEL_ALL;
    return s;
}

Bytes encodeShape(const Shape& s, int sl) {
    Wr w(8, sl);
    bool hasmax = false;
    for (size_t i = 0; i < s.maxdims.size() && i < s.dims.size(); i++) {
        hasmax |= s.maxdims[i] != s.dims[i];
    }
    w.u1(2);
    w.u1(s.cls == 2 ? s.dims.size() : 0);
    w.u1(hasmax ? 1 : 0);
    w.u1(s.cls == 1 ? 0 : (s.cls == 2 ? 1 : 2));
    if (s.cls == 2) {
        for (size_t i = 0; i < s.dims.size(); i++) {
            w.len(s.dims[i]);
        }
        if (hasmax)
            for (size_t i = 0; i < s.dims.size(); i++) {
                w.len(s.maxdims[i]);
            }
    }
    return w.b;
}

/* ---------------------------------------------------------------- stored selections */
enum { SELW_NONE = 0, SELW_POINTS = 1, SELW_HYPER = 2, SELW_ALL = 3 };

/* the corners (first, last) of a hyperslab's blocks */
std::vector<u64> hyperBlocks(const Shape& s) {
    std::vector<u64> out;
    int r = s.rank();
    if (s.sel == SEL_HYPER && s.slabs.size() == 1) {
        const Slab& sl = s.slabs[0];
        std::vector<u64> ci(r, 0);
        for (int i = 0; i < r; i++)
            if (!sl.count[i]) {
                return out;
            }
        for (;;) {
            for (int i = 0; i < r; i++) {
                out.push_back(sl.start[i] + ci[i] * sl.stride[i]);
            }
            for (int i = 0; i < r; i++) {
                out.push_back(sl.start[i] + ci[i] * sl.stride[i] + sl.block[i] - 1);
            }
            int d = r - 1;
            for (; d >= 0; d--) {
                if (++ci[d] < sl.count[d]) {
                    break;
                }
                ci[d] = 0;
            }
            if (d < 0) {
                break;
            }
        }
        return out;
    }
    if (s.sel == SEL_ALL) {
        for (int i = 0; i < r; i++) {
            out.push_back(0);
        }
        for (int i = 0; i < r; i++) {
            out.push_back(s.dims[i] - 1);
        }
        return out;
    }
    s.rows([&](const u64 * c, u64 l) {
        for (int i = 0; i < r; i++) {
            out.push_back(c[i]);
        }
        for (int i = 0; i < r; i++) {
            out.push_back(c[i] + (i == r - 1 ? l - 1 : 0));
        }
    });
    return out;
}

Bytes encodeSel(const Shape& s, bool regular) {
    Wr w;
    if (s.sel == SEL_ALL || s.sel == SEL_NONE) {
        w.u4(s.sel == SEL_ALL ? SELW_ALL : SELW_NONE);
        w.u4(1);
        w.u4(0);
        w.u4(0);
        return w.b;
    }
    int r = s.rank();
    if (s.sel == SEL_POINTS) {
        size_t np = s.pts.size() / r;
        w.u4(SELW_POINTS);
        w.u4(1);
        w.u4(0);
        w.u4(8 + np * r * 4);
        w.u4(r);
        w.u4(np);
        for (size_t i = 0; i < s.pts.size(); i++) {
            w.u4(s.pts[i]);
        }
        return w.b;
    }
    if (regular && s.slabs.size() == 1) {      // version 2: 64-bit, and may be unlimited
        const Slab& sl = s.slabs[0];
        w.u4(SELW_HYPER);
        w.u4(2);
        w.u1(1);
        w.u4(4 + 32 * r);
        w.u4(r);
        for (int d = 0; d < r; d++) {
            w.u8_(sl.start[d]);
            w.u8_(sl.stride[d]);
            w.u8_(sl.count[d]);
            w.u8_(sl.block[d]);
        }
        return w.b;
    }
    std::vector<u64> b = hyperBlocks(s);
    for (size_t i = 0; i < b.size(); i++)
        if (b[i] >> 32) {
            fail("this selection has coordinates that do not fit its stored form");
        }
    size_t nb = b.size() / (2 * r);
    w.u4(SELW_HYPER);
    w.u4(1);
    w.u4(0);
    w.u4(8 + nb * r * 8);
    w.u4(r);
    w.u4(nb);
    for (size_t i = 0; i < b.size(); i++) {
        w.u4(b[i]);
    }
    return w.b;
}
/* separate blocks that form a regular pattern as one hyperslab */
static void regularize(Shape& s) {
    const size_t n = s.slabs.size();
    const int r = s.rank();
    if (n < 2) {
        return;
    }
    Slab p = s.slabs[0];
    u64 all = 1;
    for (int d = 0; d < r; d++) {
        std::vector<u64> at(n);
        for (size_t i = 0; i < n; i++) {
            at[i] = s.slabs[i].start[d];
            if (s.slabs[i].block[d] != p.block[d]) {
                return;
            }
        }
        std::sort(at.begin(), at.end());
        at.erase(std::unique(at.begin(), at.end()), at.end());
        p.start[d] = at[0];
        p.count[d] = at.size();
        p.stride[d] = at.size() > 1 ? at[1] - at[0] : 1;
        for (size_t i = 1; i < at.size(); i++)
            if (at[i] - at[i - 1] != p.stride[d]) {
                return;
            }
        if (at.size() > 1 && p.stride[d] < p.block[d]) {
            return;
        }
        all *= at.size();
        if (all > n) {
            return;
        }
    }
    std::vector<std::vector<u64> > seen(n);
    for (size_t i = 0; i < n; i++) {
        seen[i] = s.slabs[i].start;
    }
    std::sort(seen.begin(), seen.end());
    if (all != n || std::unique(seen.begin(), seen.end()) != seen.end()) {
        return;
    }
    s.slabs.assign(1, p);
}

void decodeSel(Rd& r, Shape& s, bool anyrank) {
    u32 type = r.u4(), ver = r.u4();
    int rank = s.rank();
    if (type == SELW_ALL) {
        s.selectAll();
        r.skip(std::min<size_t>(8, r.left()));
        return;
    }
    if (type == SELW_NONE) {
        s.selectNone();
        r.skip(std::min<size_t>(8, r.left()));
        return;
    }
    if (type != SELW_POINTS && type != SELW_HYPER) {
        fail("unknown kind of selection");
    }
    int enc = 4;
    u8 flags = 0;
    if (ver >= 3) {
        flags = r.u1();
        enc = r.u1();
        if (type == SELW_POINTS) {
            enc = flags;    // points v2: first byte is enc size
        }
    } else if (ver == 2) {
        if (type == SELW_POINTS) {
            enc = r.u1();
        } else {
            flags = r.u1();
            r.u4();
        }
    } else {
        r.u4();
        r.u4();
    }
    if (enc < 1 || enc > 8) {
        fail("bad size of the numbers in a selection");
    }
    u32 rk = r.u4();
    if (anyrank && rk && rk <= 32) {
        rank = (int)rk;
        s.cls = 2;
        s.dims.assign(rank, 0);
    }
    if (rk != (u32)rank) {
        fail("the rank of a selection does not match its dataspace");
    }
    if (type == SELW_POINTS) {
        u64 np = r.u(ver >= 2 ? enc : 4);
        s.pts.clear();
        for (u64 i = 0; i < np * rank; i++) {
            s.pts.push_back(r.u(ver >= 2 ? enc : 4));
        }
        s.sel = SEL_POINTS;
        s.slabs.clear();
        return;
    }
    if (ver >= 2 && (flags & 1)) {      // regular hyperslab
        int e = ver == 2 ? 8 : enc;
        const u64 ones = UNDEF >> (64 - 8 * e);         // in a count or block: unlimited
        Slab sl;
        sl.op = OP_SET;
        for (int d = 0; d < rank; d++) {
            sl.start.push_back(r.u(e));
            sl.stride.push_back(r.u(e));
            sl.count.push_back(r.u(e));
            sl.block.push_back(r.u(e));
            for (u64* v : {&sl.count.back(), &sl.block.back()}) {
                *v = *v == ones ? UNDEF : *v;
            }
            if (!sl.stride.back()) {
                fail("a selection with a stride of zero");
            }
        }
        s.sel = SEL_HYPER;
        s.slabs.assign(1, sl);
        return;
    }
    int e = ver == 1 ? 4 : (ver == 2 ? 8 : enc);
    u64 nb = r.u(e);
    s.slabs.clear();
    s.sel = SEL_NONE;
    for (u64 i = 0; i < nb; i++) {
        Slab sl;
        sl.op = s.slabs.empty() ? OP_SET : OP_OR;
        std::vector<u64> a(rank), b(rank);
        for (int d = 0; d < rank; d++) {
            a[d] = r.u(e);
        }
        for (int d = 0; d < rank; d++) {
            b[d] = r.u(e);
        }
        for (int d = 0; d < rank; d++) {
            sl.start.push_back(a[d]);
            sl.stride.push_back(1);
            sl.count.push_back(1);
            sl.block.push_back(b[d] - a[d] + 1);
        }
        s.slabs.push_back(sl);
        s.sel = SEL_HYPER;
    }
    regularize(s);
}

} // namespace nh5
