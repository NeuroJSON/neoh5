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
        default:
            break;
    }
    if (cls == 0) {
        return 0;
    }
    if (singleSlab(*this)) {
        u64 n = 1;
        for (size_t i = 0; i < dims.size(); i++) {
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

} // namespace nh5
