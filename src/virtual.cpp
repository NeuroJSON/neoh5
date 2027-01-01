/*
 * NeoH5 - virtual datasets: datasets whose elements are those of others, in this or other files
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 *
 * A mapping pairs a selection in the virtual dataset with one of as many elements in a source
 * dataset. Elements that no source provides have the fill value. A selection can be unlimited
 * along one dimension; the virtual dataset then grows with its sources: with the extent of one
 * source, or with the number of sources whose names count up from 0 (the "%b" in a name).
 */
#include "nh5.hpp"
#include <algorithm>
#include <cstdlib>

namespace nh5 {

typedef std::vector<u64> Vec;

struct VSource {
    FileP file;                 // null: the virtual dataset's own file
    DatasetP ds;
};
static const size_t kKeepOpen = 128;    // sources held open between reads

/* ---------------------------------------------------------------- one dimension of a selection */
struct Axis {
    u64 start = 0, stride = 1, block = 1, total = 1;     // total: positions selected
    u64 pos(u64 k) const {
        return start + k / block * stride + k % block;
    }
    u64 run(u64 k) const {                               // consecutive positions from the k-th on
        return std::min(block - k % block, total - k);
    }
    u64 below(u64 x) const {                             // how many lie before x
        if (x <= start) {
            return 0;
        }
        const u64 o = x - start;
        const u64 q = o / stride;
        if (q > total / block) {
            return total;
        }
        return std::min(total, q * block + std::min(o % stride, block));
    }
    bool within(u64 lim) const {                         // no position is lim or more
        if (!total) {
            return true;
        }
        if (start >= lim) {
            return false;
        }
        const u64 room = lim - 1 - start, q = (total - 1) / block;
        return (!q || stride <= room / q) && (total - 1) % block <= room - q * stride;
    }
};

static bool isUnlimited(const Slab& s, int d) {
    return s.count[d] == UNDEF || s.block[d] == UNDEF;
}
static int unlimitedDim(const Shape& s) {
    if (s.sel == SEL_HYPER && s.slabs.size() == 1)
        for (int d = 0; d < s.rank(); d++)
            if (isUnlimited(s.slabs[0], d)) {
                return d;
            }
    return -1;
}

/* dimension d of a hyperslab, with at most lim positions */
static Axis axisOf(const Slab& s, int d, u64 lim) {
    Axis a;
    a.start = s.start[d];
    if (isUnlimited(s, d)) {
        a.total = lim;
    } else {
        if (s.block[d] && s.count[d] > (UNDEF >> 1) / s.block[d]) {
            fail("a selection is too large");
        }
        a.total = std::min(lim, s.count[d] * s.block[d]);
    }
    if (s.block[d] == UNDEF || s.count[d] == 1 || s.stride[d] == s.block[d] || !s.block[d]) {
        a.block = a.stride = std::max<u64>(1, a.total);
    } else {
        a.block = s.block[d];
        a.stride = s.stride[d];
    }
    return a;
}

/* a selection as the product of its dimensions; false: it is none (points, combined hyperslabs) */
static bool axesOf(const Shape& s, std::vector<Axis>& ax, u64 lim = UNDEF, int limdim = -1) {
    const int r = s.rank();
    ax.assign(r, Axis());
    if (s.sel == SEL_HYPER && s.slabs.size() == 1) {
        for (int d = 0; d < r; d++) {
            ax[d] = axisOf(s.slabs[0], d, d == limdim ? lim : UNDEF);
            if (d < (int)s.offset.size()) {
                ax[d].start += s.offset[d];
            }
        }
        return true;
    }
    Vec b, c;
    if (!s.box(b, c)) {
        return false;
    }
    for (int d = 0; d < r; d++) {
        ax[d].start = b[d];
        ax[d].total = c[d];
        ax[d].block = ax[d].stride = std::max<u64>(1, c[d]);
    }
    return true;
}

/* the first n positions along dimension d of an unlimited hyperslab, as a limited one */
static void limitTo(Shape& s, int d, u64 n) {
    Slab& a = s.slabs[0];
    const Axis x = axisOf(a, d, n);
    if (x.block == x.stride) {
        a.stride[d] = 1;
        a.count[d] = 1;
        a.block[d] = n;
        return;
    }
    const u64 full = n / x.block, rest = n % x.block;
    a.count[d] = full;
    if (rest) {
        Slab b = a;
        b.start[d] = x.start + full * x.stride;
        b.count[d] = 1;
        b.block[d] = rest;
        if (full) {
            b.op = OP_OR;
            s.slabs.push_back(b);
        } else {
            s.slabs[0] = b;
        }
    }
}

/* whether a selection lies inside an extent, but for one dimension */
static bool inside(const Shape& s, const Vec& dims, int except = -1) {
    if (s.sel == SEL_HYPER) {
        for (const Slab& b : s.slabs)
            for (int d = 0; d < s.rank(); d++)
                if (d != except && !axisOf(b, d, UNDEF).within(dims[d])) {
                    return false;
                }
    } else if (s.sel == SEL_POINTS) {
        for (size_t i = 0; i < s.pts.size(); i++)
            if (s.pts[i] >= dims[i % dims.size()]) {
                return false;
            }
    }
    return true;
}

/* the number of elements selected, leaving out one dimension; UNDEF: too many to count */
static u64 volume(const Shape& s, int except = -1) {
    if (s.sel != SEL_HYPER) {
        return s.nselected();
    }
    u64 all = 0;
    for (const Slab& b : s.slabs) {                      // separate blocks, or a single pattern
        u64 n = 1;
        for (int d = 0; d < s.rank(); d++) {
            const u64 k = d == except ? 1 : axisOf(b, d, UNDEF).total;
            if (k && n > (UNDEF >> 2) / k) {
                return UNDEF;
            }
            n *= k;
        }
        all += n;
        if (all > (UNDEF >> 2)) {
            return UNDEF;
        }
    }
    return all;
}

/* one past the last coordinate selected, in each dimension */
static Vec endOf(const Shape& s) {
    std::vector<Axis> ax;
    Vec e(s.rank(), 0);
    if (axesOf(s, ax)) {
        for (size_t d = 0; d < ax.size(); d++) {
            if (!ax[d].total) {
                return Vec(s.rank(), 0);
            }
            e[d] = ax[d].pos(ax[d].total - 1) + 1;
        }
        return e;
    }
    if (s.sel == SEL_HYPER) {                           // combined blocks: the union is enough
        for (const Slab& b : s.slabs) {
            for (int d = 0; d < s.rank(); d++) {
                const Axis a = axisOf(b, d, UNDEF);
                e[d] = std::max(e[d], a.total ? a.pos(a.total - 1) + 1 : 0);
            }
        }
    } else {
        for (size_t i = 0; i < s.pts.size(); i++) {
            e[i % s.rank()] = std::max(e[i % s.rank()], s.pts[i] + 1);
        }
    }
    return e;
}

/* ---------------------------------------------------------------- the stored mappings */
void Dataset::loadVirtual() {
    vmaps.clear();
    vuse.clear();
    if (st.addr == UNDEF || (st.addr == 0 && st.vidx == 0)) {
        return;
    }
    File* f = node->f;
    const Bytes b = f->gget(st.addr, st.vidx);
    if (b.size() < 5 || lookup3(b.data(), b.size() - 4) != getle(&b[b.size() - 4], 4)) {
        fail("the mappings of a virtual dataset are damaged");
    }
    Rd r = f->rd(b.data(), b.size() - 4);
    const int ver = r.u1();
    if (ver > 1) {
        fail("unknown version %d of virtual dataset mappings", ver);
    }
    const u64 n = r.len();
    for (u64 i = 0; i < n; i++) {
        VMap m;
        const u8 fl = ver ? r.u1() : 0;
        auto name = [&](int shared, std::string VMap::*what) {
            if (!(fl & shared)) {
                return r.cstr();
            }
            const u64 k = r.len();                       // the same as in an earlier mapping
            if (k >= vmaps.size()) {
                fail("the mappings of a virtual dataset are damaged");
            }
            return vmaps[(size_t)k].*what;
        };
        m.file = fl & 4 ? "." : name(1, &VMap::file);
        m.dset = name(2, &VMap::dset);
        decodeSel(r, m.src, true);
        m.dst = space;
        decodeSel(r, m.dst);
        m.sdim = unlimitedDim(m.src);
        m.ddim = unlimitedDim(m.dst);
        if (m.sdim >= 0 && m.ddim < 0) {
            fail("a virtual dataset maps an unlimited selection to a limited one");
        }
        if (!inside(m.dst, space.dims, m.ddim)) {
            fail("a mapping lies outside its virtual dataset");
        }
        if (m.src.sel != SEL_ALL) {
            u64 want = volume(m.dst, m.ddim);
            if (m.ddim >= 0 && m.sdim < 0) {             // numbered sources: one block each
                const u64 b = m.dst.slabs[0].block[m.ddim];
                want = b && want <= (UNDEF >> 2) / b ? want * b : UNDEF;
            }
            if (want == UNDEF || volume(m.src, m.sdim) != want) {
                fail("a mapping of a virtual dataset selects different numbers of elements");
            }
        }
        vmaps.push_back(m);
    }
    vuse = vmaps;                                        // refreshVirtual() resolves unlimited ones
}

/* blocks without gaps as a single one, the form in which other readers expect them; blocks that
 * number the sources stay apart */
static Shape joined(const Shape& s, bool numbers) {
    Shape o = s;
    if (o.sel == SEL_HYPER && o.slabs.size() == 1) {
        Slab& a = o.slabs[0];
        for (int d = 0; d < o.rank(); d++) {
            const bool unl = isUnlimited(a, d);
            if (a.count[d] > 1 && a.stride[d] == a.block[d] && !(unl && numbers)) {
                a.block[d] = unl ? UNDEF : a.count[d] * a.block[d];
                a.count[d] = a.stride[d] = 1;
            }
        }
    }
    return o;
}

Bytes encodeVirtual(File* f, const std::vector<VMap>& v, const Shape& sp) {
    Wr w = f->wr();
    w.u1(0);
    w.len(v.size());
    for (const VMap& m : v) {
        const int sd = unlimitedDim(m.src), dd = unlimitedDim(m.dst);
        if (m.dst.rank() != sp.rank()) {
            fail("a mapping has another rank than its virtual dataset");
        }
        if (sd >= 0 && dd < 0) {
            fail("an unlimited selection of a source needs an unlimited one in the virtual dataset");
        }
        if (!inside(m.dst, sp.dims, dd)) {
            fail("a mapping lies outside its virtual dataset");
        }
        if (dd < 0) {
            const u64 a = m.src.nselected(), b = m.dst.nselected();
            if (a != b) {
                fail("a mapping selects %llu elements of '%s' and %llu of the virtual dataset", (unsigned long long)a,
                     m.dset.c_str(), (unsigned long long)b);
            }
        } else if (sd < 0 && m.file.find("%b") == std::string::npos && m.dset.find("%b") == std::string::npos) {
            fail("an unlimited mapping needs an unlimited selection of the source, or %%b in the source's name");
        }
        w.raw(m.file.c_str(), m.file.size() + 1);
        w.raw(m.dset.c_str(), m.dset.size() + 1);
        const Bytes s = encodeSel(joined(m.src, false), true), d = encodeSel(joined(m.dst, sd < 0), true);
        w.raw(s.data(), s.size());
        w.raw(d.data(), d.size());
    }
    w.cksum();
    return w.b;
}

/* ---------------------------------------------------------------- the sources */
std::shared_ptr<VSource> Dataset::source(const VMap& m) {
    const std::string key = m.file + '\0' + m.dset;
    auto it = vopen.find(key);
    if (it != vopen.end()) {
        return it->second;
    }
    Hops guard;
    std::shared_ptr<VSource> s(new VSource());
    File* f = node->f;
    try {
        FileP t;
        if (m.file != ".") {
            const char* env = getenv("HDF5_VDS_PREFIX");
            std::string pre = env && *env ? env : vprefix;
            const std::string origin = "${ORIGIN}";
            const size_t e = f->path.find_last_of("/\\");
            const std::string here = e == std::string::npos ? "." : f->path.substr(0, e);
            for (size_t k = 0; (k = pre.find(origin, k)) != std::string::npos; k += here.size()) {
                pre.replace(k, origin.size(), here);
            }
            t = findLinked(f, m.file, pre);
            if (!t) {
                return nullptr;
            }
        }
        File* g = t ? t.get() : f;
        NodeP n = walk(g, g->node(g->root), m.dset);
        if (n->kind() != N_DATASET) {
            return nullptr;
        }
        if (n->f != f) {
            s->file = n->f->shared_from_this();
        }
        s->ds = datasetOf(n->f, n);
        if (s->ds.get() == this) {
            throw LoopError();
        }
        s->ds->refreshVirtual();
    } catch (LoopError&) {
        throw;
    } catch (Error&) {
        return nullptr;                                  // no such file or dataset
    }
    if (vopen.size() >= kKeepOpen) {
        vopen.clear();
    }
    vopen[key] = s;
    return s;
}

/* "%b" in a source's name is the number of the block; "%%" is a percent sign */
static std::string numbered(const std::string& s, u64 block) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 1 < s.size() && (s[i + 1] == 'b' || s[i + 1] == '%')) {
            o += s[++i] == 'b' ? std::to_string(block) : "%";
        } else {
            o += s[i];
        }
    }
    return o;
}

void Dataset::refreshVirtual() {
    if (st.cls != 3) {
        return;
    }
    bool any = false;
    for (const VMap& m : vmaps) {
        any |= m.ddim >= 0;
    }
    if (!any) {
        return;                                          // vuse is vmaps
    }
    vuse.clear();
    const int r = space.rank();
    Vec full(r, 0), first(r, UNDEF), fixed(r, 0);
    std::vector<char> grows(r, 0);
    for (const VMap& m : vmaps) {
        if (m.ddim < 0) {
            const Vec e = endOf(m.dst);
            for (int d = 0; d < r; d++) {
                fixed[d] = std::max(fixed[d], e[d]);
            }
            vuse.push_back(m);
            continue;
        }
        const int d = m.ddim;
        const Slab& ds = m.dst.slabs[0];
        for (int k = 0; k < r; k++)
            if (k != d) {                                // its other dimensions are needed in any case
                const Axis x = axisOf(ds, k, UNDEF);
                fixed[k] = std::max(fixed[k], x.total ? x.pos(x.total - 1) + 1 : 0);
            }
        u64 n = 0;                                       // positions along d that have a source
        grows[d] = 1;
        if (m.sdim >= 0) {
            if (std::shared_ptr<VSource> s = source(m)) {
                const Shape& x = s->ds->space;
                if (x.rank() != m.src.rank()) {
                    fail("a source of a virtual dataset has another rank than its mapping");
                }
                n = axisOf(m.src.slabs[0], m.sdim, UNDEF).below(x.dims[m.sdim]);
            }
            VMap u = m;
            u.slices = n;
            vuse.push_back(u);
        } else {
            if (ds.block[d] == UNDEF) {
                fail("numbered sources of a virtual dataset need blocks of a limited size");
            }
            u64 have = 0, miss = 0;
            for (u64 i = 0; miss <= (vview ? vgap : 0); i++) {
                VMap u = m;
                u.file = numbered(m.file, i);
                u.dset = numbered(m.dset, i);
                if (u.file == m.file && u.dset == m.dset) {
                    fail("an unlimited mapping needs an unlimited source or a numbered one");
                }
                if (!source(u)) {
                    miss++;
                    continue;
                }
                miss = 0;
                have = i + 1;
                Slab& b = u.dst.slabs[0];
                b.start[d] += i * b.stride[d];
                b.stride[d] = b.count[d] = 1;
                u.ddim = -1;
                vuse.push_back(u);
            }
            n = have * ds.block[d];
        }
        const Axis a = axisOf(ds, d, n);
        full[d] = std::max(full[d], n ? a.pos(n - 1) + 1 : 0);
        /* where the first one without a source would be; without any numbered source, nowhere */
        first[d] = std::min(first[d], n || m.sdim >= 0 ? a.pos(n) : 0);
    }
    for (int d = 0; d < r; d++)
        if (grows[d]) {
            u64 e = std::max(fixed[d], vview ? full[d] : first[d]);
            if (d < (int)space.maxdims.size()) {
                e = std::min(e, space.maxdims[d]);
            }
            space.dims[d] = e;
        }
    for (VMap& m : vuse) {
        m.dst.dims = space.dims;
    }
}

/* ---------------------------------------------------------------- transfers */
/* a dense box of a dataspace */
static Shape boxShape(const Vec& dims, const Vec& start, const Vec& count) {
    Shape s;
    s.cls = dims.empty() ? 1 : 2;
    s.dims = s.maxdims = dims;
    if (!dims.empty()) {
        Slab b;
        b.op = OP_SET;
        b.start = start;
        b.block = count;
        b.stride.assign(dims.size(), 1);
        b.count.assign(dims.size(), 1);
        s.sel = SEL_HYPER;
        s.slabs.push_back(b);
    }
    return s;
}

/* which dimension of b each one of a corresponds to, leaving out those with one position; -1: none */
static bool match(const std::vector<Axis>& a, const std::vector<Axis>& b, std::vector<int>& to) {
    to.assign(a.size(), -1);
    size_t j = 0;
    for (size_t i = 0; i < a.size(); i++) {
        if (a[i].total == 1) {
            continue;
        }
        while (j < b.size() && b[j].total == 1) {
            j++;
        }
        if (j == b.size() || b[j].total != a[i].total) {
            return false;
        }
        to[i] = (int)j++;
    }
    while (j < b.size() && b[j].total == 1) {
        j++;
    }
    return j == b.size();
}

struct Move {                   // elements to move between a source and memory
    DatasetP ds;
    std::shared_ptr<VSource> hold;
    Shape file, mem;
    u64 moff = 0, n = 0;        // the elements before mem in memory; their number
};

struct Plan {
    const Shape& fsel, &msel;
    std::vector<Axis> fx, mx;       // the selections of this transfer, if they are products
    std::vector<int> f2m;
    Vec mdims;
    u64 moff = 0;
    bool product = false;
    struct Run {
        u64 at, ord, n;
    };
    std::vector<Run> frun, mrun;    // otherwise: their runs of elements, by position and by order
    Vec flo, fhi;
    std::vector<Move> moves;
    u64 done = 0;

    Plan(const Shape& f, const Shape& m) : fsel(f), msel(m) {
        product = axesOf(f, fx) && axesOf(m, mx);
        mdims = m.dims;
        if (product && !match(fx, mx, f2m)) {
            const bool flat = mx.size() == 1 && mx[0].block >= mx[0].total;      // consecutive elements
            if (flat) {
                moff = mx[0].start;
                mdims.clear();
                mx = fx;
                for (Axis& a : mx) {
                    mdims.push_back(a.total);
                    a.start = 0;
                    a.block = a.stride = std::max<u64>(1, a.total);
                }
                match(fx, mx, f2m);
            }
            product = flat;
        }
    }

    static u64 linear(const u64* c, const Vec& dims) {
        u64 o = 0;
        for (size_t d = 0; d < dims.size(); d++) {
            o = o * dims[d] + c[d];
        }
        return o;
    }
    static std::vector<Run> runsOf(const Shape& s) {
        std::vector<Run> v;
        u64 ord = 0;
        s.rows([&](const u64 * c, u64 n) {
            const u64 at = s.rank() ? linear(c, s.dims) : 0;
            if (!v.empty() && v.back().at + v.back().n == at) {
                v.back().n += n;
            } else {
                v.push_back(Run{at, ord, n});
            }
            ord += n;
        });
        return v;
    }

    bool byAxes(const VMap& m, const std::shared_ptr<VSource>& s, const Vec& sdims) {
        std::vector<Axis> dx, sx;
        std::vector<int> d2s;
        Shape src = m.src;
        src.cls = sdims.empty() ? 1 : 2;
        src.dims = sdims;
        if (!product || !axesOf(m.dst, dx, m.slices, m.ddim) || !axesOf(src, sx, m.slices, m.sdim)) {
            return false;
        }
        for (const Axis& a : dx)
            if (!a.total) {
                return true;
            }
        if (!match(dx, sx, d2s)) {
            return false;
        }
        for (size_t d = 0; d < sx.size(); d++)
            if (!sx[d].total || !sx[d].within(sdims[d])) {
                return false;                            // some of it is missing
            }
        struct Seg {
            u64 s, m, n;
        };
        const size_t r = dx.size();
        std::vector<std::vector<Seg> > seg(r);
        u64 nbox = 1, nel = 1;
        for (size_t d = 0; d < r; d++) {
            const Axis& D = dx[d], &F = fx[d];
            for (u64 k = D.below(F.start); k < D.total;) {
                const u64 at = D.pos(k), j = F.below(at);
                if (j >= F.total) {
                    break;
                }
                if (F.pos(j) != at) {
                    k = D.below(F.pos(j));
                    continue;
                }
                Seg g = {0, 0, std::min(D.run(k), F.run(j))};
                if (d2s[d] >= 0) {
                    g.s = sx[d2s[d]].pos(k);
                    g.n = std::min(g.n, sx[d2s[d]].run(k));
                }
                if (f2m[d] >= 0) {
                    g.m = mx[f2m[d]].pos(j);
                    g.n = std::min(g.n, mx[f2m[d]].run(j));
                }
                if (!seg[d].empty() && seg[d].back().s + seg[d].back().n == g.s && seg[d].back().m + seg[d].back().n == g.m) {
                    seg[d].back().n += g.n;
                } else {
                    seg[d].push_back(g);
                }
                k += g.n;
            }
            if (seg[d].empty()) {
                return true;                             // nothing in common
            }
            u64 n = 0;
            for (const Seg& g : seg[d]) {
                n += g.n;
            }
            nel *= n;
            nbox *= seg[d].size();
        }
        /* a few boxes are moved one by one, many small ones together as runs of elements */
        const bool boxes = nbox <= 16 || nel / nbox >= 4096;
        Move all;
        all.ds = s->ds;
        all.hold = s;
        all.moff = moff;
        Shape& fr = all.file, &mr = all.mem;
        fr.sel = mr.sel = SEL_RUNS;
        fr.dims = fr.maxdims = sdims;
        mr.dims = mr.maxdims = mdims;
        fr.cls = sdims.empty() ? 1 : 2;
        mr.cls = mdims.empty() ? 1 : 2;
        std::vector<size_t> i(r, 0);
        for (;;) {
            Vec sb(sx.size()), sc(sx.size(), 1), mb(mx.size()), mc(mx.size(), 1);
            u64 n = 1;
            for (size_t d = 0; d < sx.size(); d++) {
                sb[d] = sx[d].start;
            }
            for (size_t d = 0; d < mx.size(); d++) {
                mb[d] = mx[d].start;
            }
            for (size_t d = 0; d < r; d++) {
                const Seg& g = seg[d][i[d]];
                n *= g.n;
                if (d2s[d] >= 0) {
                    sb[d2s[d]] = g.s;
                    sc[d2s[d]] = g.n;
                }
                if (f2m[d] >= 0) {
                    mb[f2m[d]] = g.m;
                    mc[f2m[d]] = g.n;
                }
            }
            if (boxes) {
                Move v;
                v.ds = s->ds;
                v.hold = s;
                v.moff = moff;
                v.n = n;
                v.file = boxShape(sdims, sb, sc);
                v.mem = boxShape(mdims, mb, mc);
                moves.push_back(v);
            } else {
                add(fr, boxShape(sdims, sb, sc));
                add(mr, boxShape(mdims, mb, mc));
            }
            int d = (int)r - 1;
            for (; d >= 0; d--) {
                if (++i[d] < seg[d].size()) {
                    break;
                }
                i[d] = 0;
            }
            if (d < 0) {
                break;
            }
        }
        if (!boxes) {
            all.n = nel;
            moves.push_back(all);
        }
        done += nel;
        return true;
    }
    static void add(Shape& to, const Shape& box) {
        const int r = to.rank();
        box.rows([&](const u64 * c, u64 n) {
            to.pts.insert(to.pts.end(), c, c + r);
            to.lens.push_back(n);
        });
    }

    void byRuns(const VMap& m, const std::shared_ptr<VSource>& s, const Vec& sdims) {
        if (frun.empty()) {
            frun = runsOf(fsel);
            std::sort(frun.begin(), frun.end(), [](const Run & a, const Run & b) {
                return a.at < b.at;
            });
            mrun = runsOf(msel);
            fsel.bounds(flo, fhi);
        }
        Shape dst = m.dst, src = m.src;
        src.cls = sdims.empty() ? 1 : 2;
        src.dims = sdims;
        if (m.ddim >= 0) {
            limitTo(dst, m.ddim, m.slices);
            limitTo(src, m.sdim, m.slices);
        }
        if (src.sel == SEL_HYPER && src.slabs.size() > 1) {      // in full, also if the source is now smaller
            const Vec e = endOf(src);
            for (size_t d = 0; d < e.size(); d++) {
                src.dims[d] = std::max(src.dims[d], e[d]);
            }
        }
        if (src.sel == SEL_ALL && src.npoints() != volume(dst)) {
            fail("the source '%s' of a virtual dataset has another size than its mapping", m.dset.c_str());
        }
        /* what the transfer and the mapping share: (order in the mapping, order in memory, number) */
        std::vector<Run> both;
        u64 ord = 0;
        const int r = dst.rank();
        dst.rows([&](const u64 * c, u64 n) {
            bool in = c[r - 1] <= fhi[r - 1] && c[r - 1] + n > flo[r - 1];
            for (int d = 0; d < r - 1; d++) {
                in &= c[d] >= flo[d] && c[d] <= fhi[d];
            }
            const u64 a = linear(c, dst.dims), e = a + n;
            if (in) {
                auto k = std::upper_bound(frun.begin(), frun.end(), a, [](u64 x, const Run & q) {
                    return x < q.at;
                });
                if (k != frun.begin()) {
                    --k;
                }
                for (; k != frun.end() && k->at < e; ++k) {
                    const u64 lo = std::max(a, k->at), hi = std::min(e, k->at + k->n);
                    if (lo < hi) {
                        both.push_back(Run{ord + (lo - a), k->ord + (lo - k->at), hi - lo});
                    }
                }
            }
            ord += n;
        });
        if (both.empty()) {
            return;
        }
        Move v;
        v.ds = s->ds;
        v.hold = s;
        Shape& fr = v.file, &mr = v.mem;
        fr.sel = mr.sel = SEL_RUNS;
        fr.dims = fr.maxdims = sdims;
        fr.cls = sdims.empty() ? 1 : 2;
        u64 msize = 1;
        for (u64 x : msel.dims) {
            msize *= x;
        }
        mr.dims.assign(1, msize);
        mr.maxdims = mr.dims;
        size_t k = 0;
        ord = 0;
        const int sr = src.rank();
        Vec at(sr);
        src.rows([&](const u64 * c, u64 n) {
            for (; k < both.size() && both[k].at < ord + n; k++) {
                const u64 lo = std::max(ord, both[k].at), hi = std::min(ord + n, both[k].at + both[k].n);
                bool in = true;                          // a source can have become smaller
                for (int d = 0; d < sr; d++) {
                    at[d] = c[d];
                    in &= c[d] < sdims[d];
                }
                u64 len = hi - lo;
                if (sr) {
                    at[sr - 1] += lo - ord;
                    in &= at[sr - 1] < sdims[sr - 1];
                    len = in ? std::min(len, sdims[sr - 1] - at[sr - 1]) : 0;
                }
                if (len) {
                    fr.pts.insert(fr.pts.end(), at.begin(), at.end());
                    fr.lens.push_back(len);
                    toMemory(mr, both[k].ord + (lo - both[k].at), len);
                    v.n += len;
                }
                if (both[k].at + both[k].n > ord + n) {
                    break;                               // goes on in the next run of the source
                }
            }
            ord += n;
        });
        if (v.n) {
            done += v.n;
            moves.push_back(v);
        }
    }
    void toMemory(Shape& mr, u64 ord, u64 n) const {
        auto k = std::upper_bound(mrun.begin(), mrun.end(), ord, [](u64 x, const Run & q) {
            return x < q.ord;
        }) - 1;
        while (n) {
            const u64 in = ord - k->ord, l = std::min(n, k->n - in);
            mr.pts.push_back(k->at + in);
            mr.lens.push_back(l);
            ord += l;
            n -= l;
            ++k;
        }
    }
};

/* whether two ranges of coordinates meet, to pass over distant mappings quickly */
static bool apart(const Shape& a, const Vec& lo, const Vec& hi) {
    if (a.sel != SEL_HYPER || a.slabs.size() != 1) {
        return false;
    }
    const Slab& s = a.slabs[0];
    for (size_t d = 0; d < lo.size(); d++) {
        if (s.start[d] > hi[d] || (!isUnlimited(s, (int)d) && s.start[d] + (s.count[d] - 1) * s.stride[d] + s.block[d] <= lo[d])) {
            return true;
        }
    }
    return false;
}

void Dataset::virtualIO(const Type& mt, const Shape& fsel, const Shape& msel, u8* buf, bool wr) {
    Hops guard;
    const u64 n = fsel.nselected();
    const int r = space.rank();
    const Vec fe = endOf(fsel.sel == SEL_RUNS ? space : fsel);
    Vec lo(r, 0), hi(fe);
    for (int d = 0; d < r; d++) {
        hi[d] = hi[d] ? hi[d] - 1 : 0;
    }
    if (fsel.sel == SEL_HYPER && fsel.slabs.size() == 1 && fsel.offset.empty()) {
        lo = fsel.slabs[0].start;
    }
    Plan p(fsel, msel);
    for (const VMap& m : vuse) {
        if (!m.slices || m.dst.sel == SEL_NONE || (fsel.offset.empty() && apart(m.dst, lo, hi))) {
            continue;
        }
        std::shared_ptr<VSource> s = source(m);
        if (!s) {
            if (wr) {
                fail("the source '%s' in '%s' of a virtual dataset is missing", m.dset.c_str(), m.file.c_str());
            }
            continue;
        }
        const Vec& sd = s->ds->space.dims;
        if (m.src.sel != SEL_ALL && m.src.sel != SEL_NONE && m.src.rank() != (int)sd.size()) {
            fail("the source '%s' of a virtual dataset has another rank than its mapping", m.dset.c_str());
        }
        if (!p.byAxes(m, s, sd)) {
            p.byRuns(m, s, sd);
        }
    }
    if (wr) {
        if (p.done < n) {
            fail("cannot write to elements of a virtual dataset that have no source");
        }
        for (const Move& v : p.moves) {
            v.ds->write(mt, v.file, v.mem, buf + v.moff * mt.size);
        }
        return;
    }
    if (p.done < n || p.moves.size() > 1) {              // the fill value first
        Conv cv;
        cv.f = node->f;
        cv.srcfile = true;
        const Bytes one = fill.empty() ? Bytes(ftype->size, 0) : fill;
        Bytes el(mt.size, 0);
        const bool shared = !mt.hasvlen();
        if (shared) {
            cv.run(*ftype, one.data(), mt, el.data(), 1);
        }
        msel.rows([&](const u64 * c, u64 k) {
            u8* q = buf + (msel.rank() ? Plan::linear(c, msel.dims) : 0) * mt.size;
            for (u64 i = 0; i < k; i++, q += mt.size) {
                if (shared) {
                    memcpy(q, el.data(), mt.size);
                } else if (p.done < n) {
                    cv.run(*ftype, one.data(), mt, q, 1);
                }
            }
        });
    }
    for (const Move& v : p.moves) {
        v.ds->read(mt, v.file, v.mem, buf + v.moff * mt.size);
    }
}

} // namespace nh5
