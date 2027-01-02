/*
 * NeoH5 - element types: decoding, encoding, layouts and conversion
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#if defined(__GNUC__) && !defined(__clang__)
    #pragma GCC optimize ("tree-vectorize")     // the conversion loops; not on at -O2 before GCC 12
#endif
#include "nh5.hpp"
#include <cmath>
#include <cstdlib>
#include <limits>
#include <algorithm>
#include <type_traits>

namespace nh5 {

static const bool HOSTBE = [] {
    u16 x = 1;
    const u8* p = reinterpret_cast<const u8*>(&x);
    return p[0] == 0;
}();

/* in-memory vlen layouts (match HDF5's hvl_t and char*) */
struct hvl {
    size_t len;
    void* p;
};
static const size_t VSTR_MSIZE = sizeof(char*);
static const size_t VSEQ_MSIZE = sizeof(hvl);
static size_t VFSIZE(int so) {
    return 4 + so + 4;
}

/* ---------------------------------------------------------------- constructors */
TypeP mkint(int bytes, bool sign, bool be) {
    TypeP t(new Type());
    t->cls = T_INT;
    t->size = bytes;
    t->sign = sign;
    t->be = be;
    t->prec = bytes * 8;
    return t;
}
TypeP mkfloat(int bytes, bool be) {
    TypeP t(new Type());
    t->cls = T_FLOAT;
    t->size = bytes;
    t->be = be;
    t->prec = bytes * 8;
    t->norm = 2;
    if (bytes == 8) {
        t->epos = 52, t->esize = 11, t->mpos = 0, t->msize = 52, t->ebias = 1023, t->signpos = 63;
    } else if (bytes == 4) {
        t->epos = 23, t->esize = 8, t->mpos = 0, t->msize = 23, t->ebias = 127, t->signpos = 31;
    } else if (bytes == 2) {
        t->epos = 10, t->esize = 5, t->mpos = 0, t->msize = 10, t->ebias = 15, t->signpos = 15;
    } else {
        fail("unsupported float size %d", bytes);
    }
    return t;
}
TypeP mklongdouble() {
    typedef std::numeric_limits<long double> L;
    if (sizeof(long double) == 8 || L::max_exponent != 16384 || (L::digits != 64 && L::digits != 113)) {
        return mkfloat(8, HOSTBE);
    }
    TypeP t = mkfloat(8, HOSTBE);
    const bool x87 = L::digits == 64;          // 80 bits with a stored leading one; else IEEE's 128 bits
    t->size = sizeof(long double);
    t->prec = x87 ? 80 : 128;
    t->norm = x87 ? 0 : 2;
    t->epos = t->msize = x87 ? 64 : 112;
    t->esize = 15;
    t->ebias = 16383;
    t->signpos = x87 ? 79 : 127;
    return t;
}
TypeP mkcomplex(const TypeP& part) {
    if (part->cls != T_FLOAT) {
        fail("the parts of a complex number must be floating-point numbers");
    }
    TypeP t(new Type());
    t->cls = T_COMPLEX;
    t->base = clone(part);
    t->size = 2 * part->size;
    t->be = part->be;
    t->prec = (u16)(8 * t->size);
    return t;
}
TypeP mkstr(size_t n, bool vlen, u8 pad, u8 cset) {
    TypeP t(new Type());
    t->cls = T_STRING;
    t->vstr = vlen;
    t->size = vlen ? VSTR_MSIZE : n;
    t->strpad = pad;
    t->cset = cset;
    t->prec = (u16)(8 * (vlen ? 1 : n));
    return t;
}
TypeP clone(const TypeP& t) {
    TypeP c(new Type(*t));
    c->locked = false;
    c->named = UNDEF;
    c->nfile = nullptr;
    return c;
}

bool Type::hasvlen() const {
    if (isvlen()) {
        return true;
    }
    if (cls == T_COMPOUND) {
        for (size_t i = 0; i < fields.size(); i++)
            if (fields[i].type->hasvlen()) {
                return true;
            }
    }
    if (cls == T_ARRAY) {
        return base->hasvlen();
    }
    return false;
}

static void relayout(Type& t, bool tofile, int so) {
    if (t.cls == T_STRING && t.vstr) {
        t.size = tofile ? VFSIZE(so) : VSTR_MSIZE;
    } else if (t.cls == T_VLEN) {
        t.base = tofile ? fileLayout(t.base) : memLayout(t.base);
        t.size = tofile ? VFSIZE(so) : VSEQ_MSIZE;
    } else if (t.cls == T_ARRAY) {
        t.base = tofile ? fileLayout(t.base) : memLayout(t.base);
        u64 n = 1;
        for (size_t i = 0; i < t.adims.size(); i++) {
            n *= t.adims[i];
        }
        t.size = (size_t)(n * t.base->size);
    } else if (t.cls == T_COMPOUND) {
        std::vector<size_t> ord(t.fields.size());
        for (size_t i = 0; i < ord.size(); i++) {
            ord[i] = i;
        }
        std::sort(ord.begin(), ord.end(), [&](size_t a, size_t b) {
            return t.fields[a].off < t.fields[b].off;
        });
        i64 delta = 0;
        for (size_t k = 0; k < ord.size(); k++) {
            Field& f = t.fields[ord[k]];
            size_t old = f.type->size;
            f.type = tofile ? fileLayout(f.type) : memLayout(f.type);
            f.off = (size_t)((i64)f.off + delta);
            delta += (i64)f.type->size - (i64)old;
        }
        t.size = (size_t)((i64)t.size + delta);
    }
}
TypeP fileLayout(const TypeP& t) {
    if (!t->hasvlen()) {
        return t;
    }
    TypeP c(new Type(*t));
    relayout(*c, true, 8);
    return c;
}
TypeP memLayout(const TypeP& t) {
    if (!t->hasvlen()) {
        return t;
    }
    TypeP c(new Type(*t));
    relayout(*c, false, 8);
    return c;
}

static bool custom(const Type& t);

TypeP nativeOf(const TypeP& t) {
    TypeP c(new Type(*t));
    c->locked = false;
    c->named = UNDEF;
    switch (t->cls) {
        case T_INT:
        case T_BITS:
        case T_FLOAT:
        case T_TIME:
            c->be = HOSTBE;
            if (custom(*t) && t->cls == T_FLOAT) {
                return mkfloat(8, HOSTBE);
            }
            if (custom(*t)) {            // all bits in use, the same number of bytes (rounded up)
                const size_t sz = t->size;
                c = mkint(sz <= 2 ? (int)sz : (sz <= 4 ? 4 : 8), t->sign, HOSTBE);
                c->cls = t->cls;
            }
            return c;
        case T_ENUM:
            c->base = nativeOf(t->base);
            for (size_t i = 0; i < c->evals.size(); i++)
                if (t->base->be != HOSTBE) {
                    std::reverse(c->evals[i].begin(), c->evals[i].end());
                }
            return c;
        case T_COMPLEX:
            return mkcomplex(nativeOf(t->base));
        case T_ARRAY:
        case T_VLEN:
            c->base = nativeOf(t->base);
            relayout(*c, false, 8);
            return c;
        case T_COMPOUND: {
            size_t off = 0, maxal = 1;
            for (size_t i = 0; i < c->fields.size(); i++) {
                TypeP ft = nativeOf(t->fields[i].type);
                size_t al;
                const Type* b = ft.get();
                while (b->cls == T_ARRAY || b->cls == T_COMPLEX) {
                    b = b->base.get();
                }
                al = (b->cls == T_COMPOUND || b->cls == T_STRING || b->cls == T_OPAQUE) ? 1 : b->size;
                if (b->isvlen()) {
                    al = sizeof(void*);
                }
                if (b->cls == T_COMPOUND) {
                    al = 8;
                }
                if (al > 8) {
                    al = 8;
                }
                if (al == 0) {
                    al = 1;
                }
                off = (off + al - 1) / al * al;
                c->fields[i].off = off;
                c->fields[i].type = ft;
                off += ft->size;
                maxal = std::max(maxal, al);
            }
            c->size = std::max<size_t>(1, (off + maxal - 1) / maxal * maxal);
            return c;
        }
        default:
            return memLayout(c);
    }
}

bool same(const Type& a, const Type& b) {
    if (a.cls != b.cls || a.size != b.size) {
        return false;
    }
    switch (a.cls) {
        case T_INT:
        case T_BITS:
            return a.be == b.be && (a.cls == T_BITS || a.sign == b.sign) && a.prec == b.prec && a.bitoff == b.bitoff && a.pad == b.pad;
        case T_FLOAT:
            return a.be == b.be && a.prec == b.prec && a.bitoff == b.bitoff && a.pad == b.pad && a.epos == b.epos && a.esize == b.esize && a.mpos == b.mpos && a.msize == b.msize
                   && a.ebias == b.ebias && a.norm == b.norm && a.signpos == b.signpos;
        case T_STRING:
            return a.vstr == b.vstr && a.strpad == b.strpad && a.cset == b.cset;
        case T_OPAQUE:
            return a.tag == b.tag;
        case T_REF:
            return a.rtype == b.rtype;
        case T_COMPOUND:
            if (a.fields.size() != b.fields.size()) {
                return false;
            }
            for (size_t i = 0; i < a.fields.size(); i++)
                if (a.fields[i].name != b.fields[i].name || a.fields[i].off != b.fields[i].off || !same(*a.fields[i].type, *b.fields[i].type)) {
                    return false;
                }
            return true;
        case T_ENUM:
            if (a.fields.size() != b.fields.size() || !same(*a.base, *b.base)) {
                return false;
            }
            for (size_t i = 0; i < a.fields.size(); i++)
                if (a.fields[i].name != b.fields[i].name || a.evals[i] != b.evals[i]) {
                    return false;
                }
            return true;
        case T_ARRAY:
            return a.adims == b.adims && same(*a.base, *b.base);
        case T_VLEN:
        case T_COMPLEX:
            return same(*a.base, *b.base);
        default:
            return true;
    }
}

std::string Type::desc() const {
    static const char* nm[] = {"int", "float", "time", "string", "bitfield", "opaque", "compound", "reference", "enum", "vlen", "array", "complex"};
    char b[64];
    snprintf(b, sizeof(b), "%s%s%zu%s", (cls == T_INT && !sign) ? "u" : "", nm[cls], size, be ? "be" : "");
    std::string s = b;
    if (cls == T_STRING && vstr) {
        s = "vlen-string";
    }
    if (cls == T_COMPOUND) {
        s += "{";
        for (size_t i = 0; i < fields.size(); i++) {
            s += (i ? "," : "") + fields[i].name + ":" + fields[i].type->desc();
        }
        s += "}";
    }
    if (base) {
        s += "<" + base->desc() + ">";
    }
    return s;
}

/* ---------------------------------------------------------------- decode/encode */
static std::string padname(Rd& r, int ver) {
    size_t s = r.pos();
    std::string n = r.cstr();
    if (ver < 3) {
        size_t used = r.pos() - s;
        r.skip(((used + 7) / 8 * 8 - used) > r.left() ? r.left() : (used + 7) / 8 * 8 - used);
    }
    return n;
}

/* the largest element a datatype message may declare (256 MiB): larger sizes only come from
   corrupt files, and would be allocated as fill values and conversion buffers */
static const u64 kMaxTypeSize = (u64)1 << 28;

TypeP decodeType(Rd& r, File* f) {
    TypeP t(new Type());
    u8 cv = r.u1();
    int ver = cv >> 4;
    t->cls = (TClass)(cv & 15);
    u32 bf = (u32)r.u(3);
    t->size = r.u4();
    if (!t->size) {
        fail("a datatype has a size of zero");
    }
    if (t->size > kMaxTypeSize) {
        fail("datatype size too large");   /* a corrupt message: no element is this big */
    }
    switch (t->cls) {
        case T_INT:
        case T_BITS:
            t->be = bf & 1;
            t->sign = (bf >> 3) & 1;
            if (t->cls == T_BITS) {
                t->sign = false;
            }
            t->pad = (bf >> 1) & 3;
            t->bitoff = r.u2();
            t->prec = r.u2();
            break;
        case T_FLOAT:
            t->be = bf & 1;
            if (bf & 0x40) {
                fail("VAX floats unsupported");
            }
            t->pad = (bf >> 1) & 7;
            t->norm = (bf >> 4) & 3;
            t->signpos = (bf >> 8) & 0xff;
            t->bitoff = r.u2();
            t->prec = r.u2();
            t->epos = r.u1();
            t->esize = r.u1();
            t->mpos = r.u1();
            t->msize = r.u1();
            t->ebias = r.u4();
            break;
        case T_TIME:
            t->be = bf & 1;
            t->prec = r.u2();
            break;
        case T_STRING:
            t->strpad = bf & 15;
            t->cset = (bf >> 4) & 15;
            t->prec = (u16)(8 * t->size);
            break;
        case T_OPAQUE: {
            size_t n = bf & 0xff;
            std::string tg = r.str(n);
            t->tag = std::string(tg.c_str());
            break;
        }
        case T_COMPOUND: {
            size_t nm = bf & 0xffff;
            for (size_t i = 0; i < nm; i++) {
                Field fl;
                fl.name = padname(r, ver);
                if (ver >= 3) {
                    fl.off = (size_t)r.u(bytesfor(t->size));
                } else {
                    fl.off = r.u4();
                }
                std::vector<u64> ad;
                if (ver == 1) {
                    int nd = r.u1();
                    r.skip(3 + 4 + 4);
                    for (int k = 0; k < 4; k++) {
                        u32 d = r.u4();
                        if (k < nd) {
                            ad.push_back(d);
                        }
                    }
                }
                fl.type = decodeType(r, f);
                if (!ad.empty()) {
                    TypeP a(new Type());
                    a->cls = T_ARRAY;
                    a->adims = ad;
                    a->base = fl.type;
                    u64 n = 1;
                    for (size_t k = 0; k < ad.size(); k++) {
                        n *= ad[k];
                        if (n > kMaxTypeSize / std::max<size_t>(1, fl.type->size)) {
                            fail("datatype size too large");
                        }
                    }
                    a->size = (size_t)(n * fl.type->size);
                    fl.type = a;
                }
                if (fl.off > t->size || fl.type->size > t->size - fl.off) {
                    fail("compound member outside its record");   /* corrupt offset or size */
                }
                t->fields.push_back(fl);
            }
            break;
        }
        case T_REF:
            t->rtype = bf & 15;
            break;
        case T_ENUM: {
            size_t nm = bf & 0xffff;
            t->base = decodeType(r, f);
            if (t->base->size > t->size) {
                fail("enumeration base larger than the enumeration");
            }
            for (size_t i = 0; i < nm; i++) {
                Field fl;
                fl.name = padname(r, ver);
                fl.off = 0;
                fl.type = t->base;
                t->fields.push_back(fl);
            }
            for (size_t i = 0; i < nm; i++) {
                r.need(t->base->size);
                t->evals.push_back(Bytes(r.p, r.p + t->base->size));
                r.skip(t->base->size);
            }
            break;
        }
        case T_VLEN: {
            int kind = bf & 15;
            t->base = decodeType(r, f);
            if (kind == 1) {
                t->cls = T_STRING;
                t->vstr = true;
                t->strpad = (bf >> 4) & 15;
                t->cset = (bf >> 8) & 15;
                t->base.reset();
            }
            {
                /* in the file a variable-length element is its length, a heap address and an index */
                const u64 need = 4 + (u64)(f ? f->so : 8) + 4;
                if (t->size < need) {
                    fail("variable-length datatype smaller than its stored form");
                }
            }
            break;
        }
        case T_ARRAY: {
            int nd = r.u1();
            if (ver < 3) {
                r.skip(3);
            }
            for (int k = 0; k < nd; k++) {
                t->adims.push_back(r.u4());
            }
            if (ver < 3) {
                r.skip(4 * nd);
            }
            t->base = decodeType(r, f);
            {
                u64 n = 1;
                for (size_t k = 0; k < t->adims.size(); k++) {
                    n *= t->adims[k];
                    if (n > kMaxTypeSize) {
                        fail("datatype size too large");
                    }
                }
                if (n * t->base->size > t->size) {
                    fail("array datatype larger than its declared size");
                }
            }
            break;
        }
        case T_COMPLEX:
            if (!(bf & 1) || ((bf >> 1) & 3)) {
                fail("unsupported form of complex numbers");      /* only a + bi with equal parts is defined */
            }
            t->base = decodeType(r, f);
            if (t->base->cls != T_FLOAT || t->size != 2 * t->base->size) {
                fail("bad complex number datatype");
            }
            t->be = t->base->be;
            break;
        default:
            fail("unsupported datatype class %d", t->cls);
    }
    return t;
}

TypeP decodeTypeMsg(const Bytes& raw, u8 msgflags, File* f) {
    Rd r(raw.data(), raw.size(), f ? f->so : 8, f ? f->sl : 8);
    if (msgflags & 2) {   // shared: a committed datatype
        int v = r.u1();
        int st = r.u1();
        if (v == 1) {
            r.skip(6);
        }
        if (v == 3 && st == 1) {
            return decodeTypeMsg(sharedMsg(f, M_DTYPE, raw), 0, f);
        }
        u64 a = r.addr();
        NodeP n = f->node(a);
        Msg* m = n->find(M_DTYPE);
        if (!m) {
            fail("committed datatype has no datatype message");
        }
        TypeP t = decodeTypeMsg(m->data, m->flags, f);
        t->named = a;
        t->nfile = f;
        return t;
    }
    return decodeType(r, f);
}

/* The 24 class bits of a datatype message. Numbers keep their byte order in bit 0 and the fill of
   their unused bits above it; the other classes each have a layout of their own. */
static u32 classBits(const Type& t) {
    const u32 order = t.be;
    const u32 count = (u32)t.fields.size();
    const u32 tag = (u32)(t.tag.size() / 8 + 1) * 8;    // with its end mark, in whole words
    return t.cls == T_TIME ? order
           : t.cls == T_BITS ? order + 2 * (t.pad & 3)
           : t.cls == T_INT ? order + 2 * (t.pad & 3) + (t.sign ? 8 : 0)
           : t.cls == T_FLOAT ? order + 2 * (t.pad & 7) + 16 * (t.norm & 3) + 256 * t.signpos
           : t.cls == T_STRING && t.vstr ? 1 + 16 * t.strpad + 256 * t.cset
           : t.cls == T_STRING ? t.strpad + 16 * t.cset
           : t.cls == T_OPAQUE ? tag
           : t.cls == T_COMPOUND || t.cls == T_ENUM ? count
           : t.cls == T_REF ? t.rtype
           : t.cls == T_COMPLEX ? 1     // two parts of one type, in rectangular form
           : 0;
}

void encodeType(Wr& w, const Type& t) {
    int ver = 1;
    if (t.cls == T_COMPOUND || t.cls == T_ENUM || t.cls == T_ARRAY) {
        ver = 3;
    } else if (t.cls == T_COMPLEX) {
        ver = 5;
    }
    w.u1((t.cls == T_STRING && t.vstr ? (int)T_VLEN : (int)t.cls) | (ver << 4));
    w.u(classBits(t), 3);
    w.u4(t.size);
    switch (t.cls) {
        case T_INT:
        case T_BITS:
            w.u2(t.bitoff);
            w.u2(t.prec ? t.prec : 8 * t.size);
            break;
        case T_FLOAT:
            w.u2(t.bitoff);
            w.u2(t.prec ? t.prec : 8 * t.size);
            w.u1(t.epos);
            w.u1(t.esize);
            w.u1(t.mpos);
            w.u1(t.msize);
            w.u4(t.ebias);
            break;
        case T_TIME:
            w.u2(t.prec);
            break;
        case T_OPAQUE: {
            w.raw(t.tag);
            w.zeros(8 - t.tag.size() % 8);
            break;
        }
        case T_COMPOUND:
            for (size_t i = 0; i < t.fields.size(); i++) {
                w.raw(t.fields[i].name);
                w.u1(0);
                w.u(t.fields[i].off, bytesfor(t.size));
                encodeType(w, *t.fields[i].type);
            }
            break;
        case T_ENUM:
            encodeType(w, *t.base);
            for (size_t i = 0; i < t.fields.size(); i++) {
                w.raw(t.fields[i].name);
                w.u1(0);
            }
            for (size_t i = 0; i < t.evals.size(); i++) {
                w.raw(t.evals[i].data(), t.evals[i].size());
            }
            break;
        case T_STRING:
            if (t.vstr) {
                TypeP c = mkint(1, false);
                encodeType(w, *c);
            }
            break;
        case T_VLEN:
        case T_COMPLEX:
            encodeType(w, *t.base);
            break;
        case T_ARRAY:
            w.u1(t.adims.size());
            for (size_t i = 0; i < t.adims.size(); i++) {
                w.u4(t.adims[i]);
            }
            encodeType(w, *t.base);
            break;
        default:
            break;
    }
}

/* ---------------------------------------------------------------- numeric conversion */
static float half2f(u16 h) {
    u32 s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023, o;
    if (e == 0) {
        if (m == 0) {
            o = s << 31;
        } else {
            e = 127 - 15 + 1;
            while (!(m & 1024)) {
                m <<= 1;
                e--;
            }
            m &= 1023;
            o = (s << 31) | (e << 23) | (m << 13);
        }
    } else if (e == 31) {
        o = (s << 31) | (255u << 23) | (m << 13);
    } else {
        o = (s << 31) | ((e - 15 + 127) << 23) | (m << 13);
    }
    float f;
    memcpy(&f, &o, 4);
    return f;
}
/* rounded to nearest, halfway cases away from zero as libhdf5 does it */
static u16 halfOf(double d) {
    u64 x;
    memcpy(&x, &d, 8);
    const u32 s = (u32)(x >> 48) & 0x8000;
    const int e = (int)((x >> 52) & 2047) - 1023 + 15;
    u64 m = x & ((1ull << 52) - 1);
    if (e == 2047 - 1023 + 15) {
        return (u16)(s | 0x7c00 | (m ? 0x200 : 0));
    }
    if (e >= 31) {
        return (u16)(s | 0x7c00);
    }
    if (e < -10) {
        return (u16)s;
    }
    m |= e > 0 ? 0 : 1ull << 52;
    const int shift = e > 0 ? 42 : 43 - e;
    u32 r = (e > 0 ? (u32)e << 10 : 0) + (u32)(m >> shift);
    r += (u32)(m >> (shift - 1)) & 1;
    return (u16)(s | r);
}

template<class D, class S> static inline D clampcv(S v) {
    if (std::is_floating_point<D>::value) {
        return (D)v;
    }
    if (std::is_floating_point<S>::value) {
        double d = (double)v;
        if (d != d) {
            return 0;
        }
        if (d >= (double)std::numeric_limits<D>::max()) {
            return std::numeric_limits<D>::max();
        }
        if (d <= (double)std::numeric_limits<D>::min()) {
            return std::numeric_limits<D>::min();
        }
        return (D)v;
    }
    // integer -> integer with clamping
    if (std::is_signed<S>::value) {
        i64 x = (i64)v;
        if (!std::is_signed<D>::value) {
            if (x < 0) {
                return 0;
            }
            if ((u64)x > (u64)std::numeric_limits<D>::max()) {
                return std::numeric_limits<D>::max();
            }
            return (D)x;
        }
        if (x > (i64)std::numeric_limits<D>::max()) {
            return std::numeric_limits<D>::max();
        }
        if (x < (i64)std::numeric_limits<D>::min()) {
            return std::numeric_limits<D>::min();
        }
        return (D)x;
    }
    u64 x = (u64)v;
    if (x > (u64)std::numeric_limits<D>::max()) {
        return std::numeric_limits<D>::max();
    }
    return (D)x;
}

typedef void (*NumFn)(const u8*, size_t, u8*, size_t, size_t);
template<class S, class D> static void numcv(const u8* s, size_t ss, u8* d, size_t ds, size_t n) {
    if (ss == sizeof(S) && ds == sizeof(D)) {       // known steps: a loop the compiler can vectorize
        for (size_t i = 0; i < n; i++) {
            S v;
            memcpy(&v, s + i * sizeof(S), sizeof(S));
            D o = clampcv<D, S>(v);
            memcpy(d + i * sizeof(D), &o, sizeof(D));
        }
        return;
    }
    for (size_t i = 0; i < n; i++, s += ss, d += ds) {
        S v;
        memcpy(&v, s, sizeof(S));
        D o = clampcv<D, S>(v);
        memcpy(d, &o, sizeof(D));
    }
}
#define NROW(S) {numcv<S,int8_t>,numcv<S,uint8_t>,numcv<S,int16_t>,numcv<S,uint16_t>,numcv<S,int32_t>,numcv<S,uint32_t>,numcv<S,int64_t>,numcv<S,uint64_t>,numcv<S,float>,numcv<S,double>}
static const NumFn NUMTAB[10][10] = {NROW(int8_t), NROW(uint8_t), NROW(int16_t), NROW(uint16_t), NROW(int32_t), NROW(uint32_t), NROW(int64_t), NROW(uint64_t), NROW(float), NROW(double)};

static int numidx(const Type& t) {
    const Type* b = &t;
    if (b->cls == T_ENUM) {
        b = b->base.get();
    }
    if (b->cls == T_INT || b->cls == T_BITS) {
        if (b->size != 1 && b->size != 2 && b->size != 4 && b->size != 8) {
            return -1;
        }
        return 2 * log2floor(b->size) + (b->sign && b->cls == T_INT ? 0 : 1);
    }
    if (b->cls == T_FLOAT) {
        if (b->size == 4 && b->esize == 8 && b->msize == 23) {
            return 8;
        }
        if (b->size == 8 && b->esize == 11 && b->msize == 52) {
            return 9;
        }
        if (b->size == 2) {
            return 10;    // half: read as a float, written from a double
        }
    }
    return -1;
}

/* Numbers with a layout of their own: integers that use only some of their bits, and floats
 * other than the IEEE 16-, 32- and 64-bit ones (80-bit extended, 128-bit, bfloat16, ...). They
 * are converted through 64-bit integers and doubles. */
static const Type& numbase(const Type& t) {
    return t.cls == T_ENUM ? *t.base : t;
}
static bool custom(const Type& t0) {
    const Type& t = numbase(t0);
    if (t.cls == T_INT || t.cls == T_BITS) {
        return t.size <= 8 && t.prec && (t.prec < 8 * t.size || t.bitoff);
    }
    if (t.cls != T_FLOAT) {
        return false;
    }
    const bool plain = t.norm == 2 && t.mpos == 0 && !t.bitoff;
    return !(plain && ((t.size == 2 && t.esize == 5 && t.msize == 10 && t.epos == 10 && t.ebias == 15)
                       || (t.size == 4 && t.esize == 8 && t.msize == 23 && t.epos == 23 && t.ebias == 127)
                       || (t.size == 8 && t.esize == 11 && t.msize == 52 && t.epos == 52 && t.ebias == 1023)));
}
static bool customOk(const Type& t0) {
    const Type& t = numbase(t0);
    if (t.cls != T_FLOAT) {
        return t.size <= 8 && (u64)t.bitoff + t.prec <= 8 * t.size;
    }
    const u64 bits = 8 * (u64)t.size;
    return t.size <= 16 && t.norm != 1 && t.esize >= 2 && t.esize <= 15 && t.msize >= 1 && t.msize <= 112
           && (u64)t.epos + t.esize <= bits && (u64)t.mpos + t.msize <= bits && t.signpos < bits;
}

/* n (up to 64) bits of a little-endian number, from bit pos */
static u64 getbits(const u8* p, int pos, int n) {
    u64 v = 0;
    for (int i = 0; i < n;) {
        int k = std::min(n - i, 8 - (pos + i) % 8);
        v |= (u64)((p[(pos + i) / 8] >> ((pos + i) % 8)) & ((1u << k) - 1)) << i;
        i += k;
    }
    return v;
}
static void setbits(u8* p, int pos, int n, u64 v) {      // into zeros
    for (int i = 0; i < n;) {
        int k = std::min(n - i, 8 - (pos + i) % 8);
        p[(pos + i) / 8] |= (u8)(((v >> i) & ((1u << k) - 1)) << ((pos + i) % 8));
        i += k;
    }
}

/* ones in the unused bits of a number, if its type wants them */
static void fillPad(const Type& t, u8* p) {
    const int top = t.bitoff + t.prec, all = 8 * (int)t.size;
    for (int i = 0; (t.pad & 1) && i < t.bitoff; i++) {
        setbits(p, i, 1, 1);
    }
    for (int i = top; (t.pad & 2) && i < all; i++) {
        setbits(p, i, 1, 1);
    }
}

static double unpackFloat(const Type& t, const u8* p) {
    const u64 e = getbits(p, t.epos, t.esize), emax = (1ull << t.esize) - 1;
    const bool explicit1 = t.norm == 0;                  // the leading one is stored
    const int drop = std::max(0, t.msize - 64);          // more mantissa than 64 bits: a sticky bit
    u64 m = getbits(p, t.mpos + drop, t.msize - drop);
    if (drop) {
        m |= getbits(p, t.mpos, drop) != 0;
    }
    double v;
    if (e == emax) {
        const u64 frac = explicit1 ? m & ~(1ull << (t.msize - drop - 1)) : m;
        v = frac ? std::numeric_limits<double>::quiet_NaN() : std::numeric_limits<double>::infinity();
    } else {
        int ex = (int)(e ? e : 1) - (int)t.ebias - (t.msize - drop) + (explicit1 ? 1 : 0);
        const u64 lead = explicit1 || !e ? 0 : 1;
        if (t.msize - drop == 64 && lead) {              // room for the implied one
            m = (m >> 1) | (m & 1) | (1ull << 63);
            ex++;
        } else if (lead) {
            m |= 1ull << (t.msize - drop);
        }
        /* a result below the normal range is rounded once, by ldexp, from 53 bits or fewer */
        v = std::ldexp((double)m, ex);
    }
    return getbits(p, t.signpos, 1) ? -v : v;
}

static void packFloat(const Type& t, double v, u8* p) {
    const u64 emax = (1ull << t.esize) - 1;
    const bool explicit1 = t.norm == 0;
    const int frac = t.msize - (explicit1 ? 1 : 0);      // fraction bits
    setbits(p, t.signpos, 1, std::signbit(v) ? 1 : 0);
    u64 e = 0, m = 0;                                    // m: the fraction's top bits, at most 52
    int mb = std::min(frac, 52);
    bool one = true;
    if (v != v) {
        e = emax;
        m = 1ull << (mb - 1);
    } else if (std::isinf(v)) {
        e = emax;
    } else if (v == 0) {
        one = false;
    } else {
        int ex;
        const double a = std::frexp(std::fabs(v), &ex);  // a in [0.5, 1)
        i64 be = (i64)ex - 1 + t.ebias;
        one = be >= 1;
        // halfway cases away from zero
        const double s = std::round(std::ldexp(a, one ? mb + 1 : (int)std::max<i64>(mb + be, -2)));
        m = (u64)s;
        e = one ? (u64)be : 0;
        if (one) {
            if (m >> (mb + 1)) {                         // rounded up to the next power of two
                m >>= 1;
                e++;
            }
            m &= (1ull << mb) - 1;
        } else if (m >> mb) {                            // rounded up to the smallest normal number
            m = 0;
            e = 1;
            one = true;
        }
        if (e >= emax) {
            e = emax;
            m = 0;
        }
    }
    setbits(p, t.epos, t.esize, e);
    setbits(p, t.mpos + frac - mb, mb, m);
    if (explicit1) {
        setbits(p, t.mpos + frac, 1, one ? 1 : 0);
    }
}

NH5_WIDE static void swapRun2(const u8* s, u8* d, size_t n) {
    for (size_t i = 0; i < n; i++) {
        u16 v;
        memcpy(&v, s + 2 * i, 2);
        v = (u16)(v << 8 | v >> 8);
        memcpy(d + 2 * i, &v, 2);
    }
}
NH5_WIDE static void swapRun4(const u8* s, u8* d, size_t n) {
    for (size_t i = 0; i < n; i++) {
        u32 v;
        memcpy(&v, s + 4 * i, 4);
        v = v << 24 | (v & 0xff00) << 8 | (v >> 8 & 0xff00) | v >> 24;
        memcpy(d + 4 * i, &v, 4);
    }
}
NH5_WIDE static void swapRun8(const u8* s, u8* d, size_t n) {
    for (size_t i = 0; i < n; i++) {
        u64 v;
        memcpy(&v, s + 8 * i, 8);
        v = (v & 0x00ff00ff00ff00ffull) << 8 | (v >> 8 & 0x00ff00ff00ff00ffull);
        v = (v & 0x0000ffff0000ffffull) << 16 | (v >> 16 & 0x0000ffff0000ffffull);
        v = v << 32 | v >> 32;
        memcpy(d + 8 * i, &v, 8);
    }
}
/* n elements of esz bytes, one after the other, in the other byte order; s may be d */
static bool swapRun(const u8* s, u8* d, size_t esz, size_t n) {
    switch (esz) {
        case 2:
            swapRun2(s, d, n);
            return true;
        case 4:
            swapRun4(s, d, n);
            return true;
        case 8:
            swapRun8(s, d, n);
            return true;
        default:
            return false;
    }
}
static void bswapN(u8* p, size_t esz, size_t stride, size_t n) {
    if (stride == esz && swapRun(p, p, esz, n)) {
        return;
    }
    for (size_t i = 0; i < n; i++, p += stride) {
        std::reverse(p, p + esz);
    }
}

static TypeP viaType(const Type& t) {
    return t.cls == T_FLOAT ? mkfloat(8, HOSTBE) : mkint(8, t.cls == T_INT && t.sign, HOSTBE);
}

static void numconv(const Type& st, const u8* s, size_t ss, const Type& dt, u8* d, size_t ds, size_t n) {
    if (custom(st) || custom(dt)) {
        const Type& t = custom(st) ? numbase(st) : numbase(dt);
        if (!customOk(t)) {
            fail("unsupported number format %s", t.desc().c_str());
        }
        const TypeP via = viaType(t);
        const size_t BLK = 1024;
        std::vector<u64> tmp(std::min(n, BLK));
        for (size_t o = 0; o < n; o += BLK) {
            const size_t m = std::min(BLK, n - o);
            u8 b[16];
            if (custom(st)) {
                for (size_t i = 0; i < m; i++) {
                    const u8* q = s + (o + i) * ss;
                    memcpy(b, q, t.size);
                    if (t.be) {
                        std::reverse(b, b + t.size);
                    }
                    if (t.cls == T_FLOAT) {
                        double v = unpackFloat(t, b);
                        memcpy(&tmp[i], &v, 8);
                    } else {
                        const int up = 64 - t.prec;
                        u64 v = getbits(b, t.bitoff, t.prec);
                        tmp[i] = t.cls == T_INT && t.sign ? (u64)((i64)(v << up) >> up) : v;
                    }
                }
                numconv(*via, (const u8*)tmp.data(), 8, dt, d + o * ds, ds, m);
            } else {
                numconv(st, s + o * ss, ss, *via, (u8*)tmp.data(), 8, m);
                for (size_t i = 0; i < m; i++) {
                    memset(b, 0, sizeof(b));
                    if (t.cls == T_FLOAT) {
                        double v;
                        memcpy(&v, &tmp[i], 8);
                        packFloat(t, v, b);
                        fillPad(t, b);
                    } else {
                        u64 v = tmp[i];
                        const u64 top = (t.prec == 64 ? 0 : 1ull << t.prec) - 1;
                        if (t.cls == T_INT && t.sign) {
                            const i64 hi = (i64)(top >> 1);
                            v = (u64)std::max(-hi - 1, std::min(hi, (i64)v));
                        } else if (t.cls == T_INT) {
                            v = std::min(v, top);
                        }
                        setbits(b, t.bitoff, t.prec, v);
                        fillPad(t, b);
                    }
                    if (t.be) {
                        std::reverse(b, b + t.size);
                    }
                    memcpy(d + (o + i) * ds, b, t.size);
                }
            }
        }
        return;
    }
    int si = numidx(st), di = numidx(dt);
    if (si < 0 || di < 0) {
        fail("unsupported numeric conversion %s -> %s", st.desc().c_str(), dt.desc().c_str());
    }
    const Type& sb = st.cls == T_ENUM ? *st.base : st;
    const Type& db = dt.cls == T_ENUM ? *dt.base : dt;
    bool sswap = sb.be != HOSTBE, dswap = db.be != HOSTBE;
    // simple identity / byte-swap fast path
    if (si == di && si != 10) {
        if (ss == st.size && ds == dt.size) {
            if (sswap != dswap && swapRun(s, d, st.size, n)) {
                return;
            }
            memcpy(d, s, n * st.size);
        } else
            for (size_t i = 0; i < n; i++) {
                memcpy(d + i * ds, s + i * ss, st.size);
            }
        if (sswap != dswap) {
            bswapN(d, dt.size, ds, n);
        }
        return;
    }
    const size_t BLK = 4096;
    Bytes tmp, tmp2;
    for (size_t o = 0; o < n; o += BLK) {
        size_t m = std::min(BLK, n - o);
        const u8* sp = s + o * ss;
        size_t sst = ss;
        if (sswap || si == 10) {
            tmp.resize(m * (si == 10 ? 4 : sb.size));
            for (size_t i = 0; i < m; i++) {
                const u8* q = sp + i * ss;
                if (si == 10) {
                    u16 h = sswap ? (u16)((q[0] << 8) | q[1]) : (u16)(q[0] | (q[1] << 8));
                    float f = half2f(h);
                    memcpy(&tmp[i * 4], &f, 4);
                } else {
                    memcpy(&tmp[i * sb.size], q, sb.size);
                }
            }
            if (sswap && si != 10) {
                bswapN(tmp.data(), sb.size, sb.size, m);
            }
            sp = tmp.data();
            sst = si == 10 ? 4 : sb.size;
        }
        int s2 = si == 10 ? 8 : si, d2 = di == 10 ? 9 : di;
        u8* dp = d + o * ds;
        if (di == 10 || dswap) {
            size_t esz = di == 10 ? 8 : db.size;
            tmp2.resize(m * esz);
            NUMTAB[s2][d2](sp, sst, &tmp2[0], esz, m);
            for (size_t i = 0; i < m; i++) {
                u8* q = dp + i * ds;
                if (di == 10) {
                    double v;
                    memcpy(&v, &tmp2[i * 8], 8);
                    u16 h = halfOf(v);
                    q[dswap ? 1 : 0] = (u8)h;
                    q[dswap ? 0 : 1] = (u8)(h >> 8);
                } else {
                    memcpy(q, &tmp2[i * esz], esz);
                    std::reverse(q, q + esz);
                }
            }
        } else {
            NUMTAB[s2][d2](sp, sst, dp, ds, m);
        }
    }
}

/* ---------------------------------------------------------------- generic conversion */
static bool isnum(const Type& t) {
    return t.cls == T_INT || t.cls == T_FLOAT || t.cls == T_BITS || (t.cls == T_ENUM);
}

/* a record that holds a complex number: two numbers whose names begin with r and i */
static bool isPair(const Type& t) {
    return t.cls == T_COMPOUND && t.fields.size() == 2 && isnum(*t.fields[0].type) && isnum(*t.fields[1].type)
           && (t.fields[0].name[0] | 32) == 'r' && (t.fields[1].name[0] | 32) == 'i';
}
/* the type and offset of a number's real (k = 0) or imaginary part; null: it has none */
static const Type* partOf(const Type& t, int k, size_t& off) {
    if (t.cls == T_COMPLEX) {
        off = k * t.base->size;
        return t.base.get();
    }
    if (t.cls == T_COMPOUND) {
        off = t.fields[k].off;
        return t.fields[k].type.get();
    }
    off = 0;
    return k ? nullptr : &t;
}

bool convertible(const Type& a, const Type& b) {
    if (a.cls == T_COMPLEX || b.cls == T_COMPLEX) {
        size_t o;
        auto good = [](const Type & t) {
            return t.cls == T_COMPLEX || isnum(t) || isPair(t);
        };
        return good(a) && good(b) && convertible(*partOf(a, 0, o), *partOf(b, 0, o));
    }
    if (isnum(a) && isnum(b)) {
        return (custom(a) ? customOk(a) : numidx(a) >= 0) && (custom(b) ? customOk(b) : numidx(b) >= 0);
    }
    if (a.cls == T_STRING && b.cls == T_STRING) {
        return true;
    }
    if (a.cls == T_COMPOUND && b.cls == T_COMPOUND) {
        return true;
    }
    if (a.cls == T_ARRAY && b.cls == T_ARRAY) {
        return a.adims == b.adims && convertible(*a.base, *b.base);
    }
    if (a.cls == T_VLEN && b.cls == T_VLEN) {
        return convertible(*a.base, *b.base);
    }
    return a.cls == b.cls;
}

static void strcopy(const Type& st, const u8* s, size_t slen, const Type& dt, u8* d) {
    size_t n = slen;
    if (st.vstr || st.strpad == 0 || st.strpad == 1) {
        const void* z = memchr(s, 0, slen);
        if (z) {
            n = (const u8*)z - s;
        }
    } else
        while (n && s[n - 1] == ' ') {
            n--;
        }
    size_t cap = dt.size;
    if (dt.strpad == 0 && n >= cap) {
        n = cap ? cap - 1 : 0;
    }
    if (n > cap) {
        n = cap;
    }
    memcpy(d, s, n);
    memset(d + n, dt.strpad == 2 ? ' ' : 0, cap - n);
}

struct Ctx {
    File* f;
    bool sf, df;
    File::HeapRef ref;              // the element of variable length read last
};

static void cvt(Ctx& c, const Type& st, const u8* s, size_t ss, const Type& dt, u8* d, size_t ds, size_t n);

/* p, n: the element's bytes, valid until the next call with c */
static void vlenRead(Ctx& c, const u8* s, u64& len, const u8*& p, size_t& n) {
    len = getle(s, 4);
    int so = c.f ? c.f->so : 8;
    u64 a = getle(s + 4, so);
    u32 idx = (u32)getle(s + 4 + so, 4);
    p = nullptr;
    n = 0;
    if (len == 0 && (a == 0 || a == UNDEF >> (64 - 8 * so))) {
        return;
    }
    if (a == 0 && idx == 0) {
        return;
    }
    c.f->gref(a, idx, c.ref);
    p = c.ref.p;
    n = c.ref.n;
}
static void vlenWrite(Ctx& c, u8* d, u64 len, const u8* data, size_t nbytes, bool isnull) {
    int so = c.f->so;
    if (isnull) {
        memset(d, 0, 4 + so + 4);
        return;
    }
    u64 col;
    u32 idx;
    c.f->gput(data, nbytes, col, idx);
    putle(d, len, 4);
    putle(d + 4, col, so);
    putle(d + 4 + so, idx, 4);
}

static void cvt(Ctx& c, const Type& st, const u8* s, size_t ss, const Type& dt, u8* d, size_t ds, size_t n) {
    if (!n) {
        return;
    }
    if (!st.hasvlen() && !dt.hasvlen() && same(st, dt)) {
        if (ss == st.size && ds == dt.size) {
            memcpy(d, s, n * st.size);
        } else
            for (size_t i = 0; i < n; i++) {
                memcpy(d + i * ds, s + i * ss, st.size);
            }
        return;
    }
    if (st.cls == T_ENUM && dt.cls == T_ENUM) {   // map by name
        Bytes sv(st.base->size);
        for (size_t i = 0; i < n; i++) {
            const u8* q = s + i * ss;
            size_t k = 0;
            for (; k < st.evals.size(); k++)
                if (!memcmp(st.evals[k].data(), q, st.base->size)) {
                    break;
                }
            size_t j = 0;
            if (k < st.evals.size())
                for (; j < dt.fields.size(); j++)
                    if (dt.fields[j].name == st.fields[k].name) {
                        break;
                    }
            if (k < st.evals.size() && j < dt.fields.size()) {
                memcpy(d + i * ds, dt.evals[j].data(), dt.base->size);
            } else {
                memset(d + i * ds, 0xff, dt.size);
            }
        }
        return;
    }
    if (st.cls == T_BITS && dt.cls == T_BITS) {         // the low bits, not a number
        const int bits = std::min(st.prec, dt.prec);
        Bytes a(st.size), b(dt.size);
        for (size_t i = 0; i < n; i++) {
            memcpy(a.data(), s + i * ss, st.size);
            std::fill(b.begin(), b.end(), 0);
            if (st.be) {
                std::reverse(a.begin(), a.end());
            }
            for (int k = 0; k < bits; k += 64) {
                const int w = std::min(64, bits - k);
                setbits(b.data(), dt.bitoff + k, w, getbits(a.data(), st.bitoff + k, w));
            }
            fillPad(dt, b.data());
            if (dt.be) {
                std::reverse(b.begin(), b.end());
            }
            memcpy(d + i * ds, b.data(), dt.size);
        }
        return;
    }
    if (isnum(st) && isnum(dt)) {
        numconv(st, s, ss, dt, d, ds, n);
        return;
    }
    if (st.cls == T_STRING && dt.cls == T_STRING) {
        for (size_t i = 0; i < n; i++) {
            const u8* q = s + i * ss;
            u8* o = d + i * ds;
            const u8* src = q;
            size_t slen = st.size;
            Bytes obj;
            char* mp = nullptr;
            bool isnull = false;
            if (st.vstr) {
                if (c.sf) {
                    u64 len;
                    size_t on;
                    vlenRead(c, q, len, src, on);
                    slen = std::min<u64>(len, on);
                    isnull = !on && getle(q + 4, c.f->so) == 0;
                } else {
                    memcpy(&mp, q, sizeof(char*));
                    src = (const u8*)mp;
                    slen = mp ? strlen(mp) : 0;
                    isnull = !mp;
                }
            }
            if (dt.vstr) {
                size_t len = slen;
                if (!st.vstr) {
                    Type tmp = dt;
                    tmp.vstr = false;
                    tmp.size = slen + 1;
                    tmp.strpad = 1;
                    Bytes b(slen + 1);
                    strcopy(st, src, slen, tmp, b.data());
                    len = strlen((char*)b.data());
                    obj.assign(b.begin(), b.begin() + len);
                    src = obj.data();
                } else {
                    const void* z = src && slen ? memchr(src, 0, slen) : nullptr;
                    if (z) {
                        len = (const u8*)z - src;
                    }
                }
                if (c.df) {
                    vlenWrite(c, o, len, src, len, isnull);
                } else {
                    char* p = nullptr;
                    if (!isnull) {
                        p = (char*)malloc(len + 1);
                        if (len) {
                            memcpy(p, src, len);
                        }
                        p[len] = 0;
                    }
                    memcpy(o, &p, sizeof(char*));
                }
            } else {
                strcopy(st, src ? src : (const u8*)"", slen, dt, o);
            }
        }
        return;
    }
    if (st.cls == T_COMPLEX || dt.cls == T_COMPLEX) {
        if (!convertible(st, dt)) {
            fail("no conversion path %s -> %s", st.desc().c_str(), dt.desc().c_str());
        }
        for (int k = 0; k < 2; k++) {
            size_t so, dof;
            const Type* sp = partOf(st, k, so), *dp = partOf(dt, k, dof);
            if (dp && sp) {
                numconv(*sp, s + so, ss, *dp, d + dof, ds, n);
            } else if (dp) {                             // a real number: no imaginary part
                for (size_t i = 0; i < n; i++) {
                    memset(d + dof + i * ds, 0, dp->size);
                }
            }
        }
        return;
    }
    if (st.cls == T_COMPOUND && dt.cls == T_COMPOUND) {
        for (size_t j = 0; j < dt.fields.size(); j++) {
            const Field& df = dt.fields[j];
            for (size_t k = 0; k < st.fields.size(); k++)
                if (st.fields[k].name == df.name) {
                    cvt(c, *st.fields[k].type, s + st.fields[k].off, ss, *df.type, d + df.off, ds, n);
                    break;
                }
        }
        return;
    }
    if (st.cls == T_ARRAY && dt.cls == T_ARRAY) {
        if (st.adims != dt.adims) {
            fail("no conversion between arrays of different shapes");
        }
        u64 m = 1;
        for (size_t k = 0; k < st.adims.size(); k++) {
            m *= st.adims[k];
        }
        for (size_t i = 0; i < n; i++) {
            cvt(c, *st.base, s + i * ss, st.base->size, *dt.base, d + i * ds, dt.base->size, (size_t)m);
        }
        return;
    }
    if (st.cls == T_VLEN && dt.cls == T_VLEN) {
        for (size_t i = 0; i < n; i++) {
            const u8* q = s + i * ss;
            u8* o = d + i * ds;
            u64 len;
            const u8* src;
            Ctx c1 = Ctx();                         // the elements may have parts in the heap, too
            c1.f = c.f;
            c1.sf = c.sf;
            c1.df = c.df;
            if (c.sf) {
                size_t on;
                vlenRead(c, q, len, src, on);
                if (len > on / std::max<size_t>(1, st.base->size)) {
                    fail("a list is longer than its object in the heap");
                }
            } else {
                hvl h;
                memcpy(&h, q, sizeof(h));
                len = h.len;
                src = (const u8*)h.p;
            }
            if (c.df) {
                Bytes b((size_t)(len * dt.base->size));
                c1.df = true;
                cvt(c1, *st.base, src, st.base->size, *dt.base, b.data(), dt.base->size, (size_t)len);
                vlenWrite(c, o, len, b.data(), b.size(), false);
            } else {
                hvl h;
                h.len = (size_t)len;
                h.p = len ? malloc((size_t)(len * dt.base->size)) : nullptr;
                if (len) {
                    memset(h.p, 0, (size_t)(len * dt.base->size));
                }
                cvt(c1, *st.base, src, st.base->size, *dt.base, (u8*)h.p, dt.base->size, (size_t)len);
                memcpy(o, &h, sizeof(h));
            }
        }
        return;
    }
    if (st.cls == dt.cls && (st.cls == T_OPAQUE || st.cls == T_REF || st.cls == T_TIME)) {
        size_t m = std::min(st.size, dt.size);
        for (size_t i = 0; i < n; i++) {
            memcpy(d + i * ds, s + i * ss, m);
            if (dt.size > m) {
                memset(d + i * ds + m, 0, dt.size - m);
            }
        }
        return;
    }
    fail("no conversion path %s -> %s", st.desc().c_str(), dt.desc().c_str());
}

void Conv::run(const Type& st, const u8* s, const Type& dt, u8* d, size_t n) {
    Ctx c;
    c.f = f;
    c.sf = srcfile;
    c.df = dstfile;
    if ((srcfile || dstfile) && !f && (st.hasvlen() || dt.hasvlen())) {
        fail("vlen conversion requires a file");
    }
    cvt(c, st, s, st.size, dt, d, dt.size, n);
}

void reclaim(const Type& t, u8* buf, size_t n) {
    if (!t.hasvlen() || !buf) {
        return;
    }
    for (size_t i = 0; i < n; i++) {
        u8* p = buf + i * t.size;
        if (t.cls == T_STRING) {
            char* s;
            memcpy(&s, p, sizeof(s));
            free(s);
            memset(p, 0, sizeof(s));
        } else if (t.cls == T_VLEN) {
            hvl h;
            memcpy(&h, p, sizeof(h));
            reclaim(*t.base, (u8*)h.p, h.len);
            free(h.p);
            memset(p, 0, sizeof(h));
        } else if (t.cls == T_COMPOUND) {
            for (size_t k = 0; k < t.fields.size(); k++) {
                reclaim(*t.fields[k].type, p + t.fields[k].off, 1);
            }
        } else if (t.cls == T_ARRAY) {
            reclaim(*t.base, p, t.size / t.base->size);
        }
    }
}

} // namespace nh5
