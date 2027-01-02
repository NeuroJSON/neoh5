/*
 * NeoH5 - the N-bit, scale-offset and LZF filters
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 *
 * N-bit (filter 5) keeps only the significant bits of integers and floats. Scale-offset
 * (filter 6) keeps differences from the chunk's minimum in as few bits as they need, for
 * floats after scaling by a power of ten. LZF (filter 32000) is Marc Lehmann's byte
 * compressor, in its published stream format. All bit streams run from the most to the
 * least significant bit.
 */
#include "nh5.hpp"
#include <algorithm>
#include <cmath>

namespace nh5 {

static const u64 kMaxChunk = 0xFFFFFFFFull;     // HDF5 chunks hold at most 4 GiB

/* ---------------------------------------------------------------- bit streams */
struct BitOut {
    Bytes& b;
    int used = 8;                               // bits taken of the last byte
    explicit BitOut(Bytes& b_) : b(b_) {}
    void put(u64 v, int n) {
        while (n > 0) {
            if (used == 8) {
                b.push_back(0);
                used = 0;
            }
            int k = std::min(n, 8 - used);
            u8 part = (u8)((v >> (n - k)) & ((1u << k) - 1));
            b.back() |= (u8)(part << (8 - used - k));
            used += k;
            n -= k;
        }
    }
    void finish() {                             // the streams end with a byte that is not full
        if (used == 8) {
            b.push_back(0);
        }
    }
};
struct BitIn {
    const u8* p, *e;
    int used = 0;
    BitIn(const u8* p_, const u8* e_) : p(p_), e(e_) {}
    u64 get(int n) {
        u64 v = 0;
        while (n > 0) {
            if (p >= e) {
                fail("packed chunk is too short");
            }
            int k = std::min(n, 8 - used);
            v = (v << k) | ((u64)(*p >> (8 - used - k)) & ((1u << k) - 1));
            used += k;
            n -= k;
            if (used == 8) {
                used = 0;
                p++;
            }
        }
        return v;
    }
};

/* ---------------------------------------------------------------- N-bit */
/* parameters: their number, "nothing to pack", elements per chunk, then the type as a tree:
 * 1 number: size, order, precision, offset; 2 array: size, element; 3 record: size, number of
 * members, (offset, member) each; 4 bytes kept as they are: size */
enum { NB_NUMBER = 1, NB_ARRAY = 2, NB_RECORD = 3, NB_BYTES = 4 };

static bool nbitParams(const Type& t, std::vector<u32>& cd) {   // returns whether packing helps
    if (t.cls == T_INT || t.cls == T_FLOAT) {
        u32 prec = t.prec ? t.prec : 8 * (u32)t.size;
        const u32 v[] = {NB_NUMBER, (u32)t.size, t.be ? 1u : 0u, prec, t.bitoff};
        cd.insert(cd.end(), v, v + 5);
        return prec < 8 * t.size;
    }
    if (t.cls == T_ARRAY) {
        cd.push_back(NB_ARRAY);
        cd.push_back((u32)t.size);
        return nbitParams(*t.base, cd);
    }
    if (t.cls == T_COMPOUND) {
        bool any = false;
        cd.push_back(NB_RECORD);
        cd.push_back((u32)t.size);
        cd.push_back((u32)t.fields.size());
        for (size_t i = 0; i < t.fields.size(); i++) {
            cd.push_back((u32)t.fields[i].off);
            any |= nbitParams(*t.fields[i].type, cd);
        }
        return any;
    }
    cd.push_back(NB_BYTES);
    cd.push_back((u32)t.size);
    return false;
}

struct NBit {
    const std::vector<u32>& cd;
    size_t k;
    explicit NBit(const std::vector<u32>& c) : cd(c), k(3) {}
    u32 next() {
        if (k >= cd.size()) {
            fail("N-bit filter parameters are incomplete");
        }
        return cd[k++];
    }
    /* walk one element of the type at cd[k]: num(size, big-endian, precision, offset, at) for
     * the numbers, raw(size, at) for the rest; at is the byte offset. Returns the type's size */
    template<class N, class R> size_t walk(size_t at, size_t room, N num, R raw, int depth = 0) {
        u32 kind = next();
        size_t size = next();
        if (!size || size > room || depth > 32) {
            fail("bad N-bit filter parameters");
        }
        if (kind == NB_NUMBER) {
            u32 be = next(), prec = next(), off = next();
            if (!prec || (u64)prec + off > 8 * (u64)size) {
                fail("bad N-bit filter parameters");
            }
            num(size, be != 0, prec, off, at);
        } else if (kind == NB_ARRAY) {
            size_t start = k, done = 0;
            while (done < size) {
                k = start;
                done += walk(at + done, size - done, num, raw, depth + 1);
            }
        } else if (kind == NB_RECORD) {
            u32 n = next();
            for (u32 i = 0; i < n; i++) {
                size_t off = next();
                if (off >= size) {
                    fail("bad N-bit filter parameters");
                }
                walk(at + off, size - off, num, raw, depth + 1);
            }
        } else if (kind == NB_BYTES) {
            raw(size, at);
        } else {
            fail("bad N-bit filter parameters");
        }
        return size;
    }
};

/* the bits [off, off + prec) of a number, from its most significant byte down: fn(byte offset,
 * number of bits, their shift within the byte) */
template<class F> static void eachByte(size_t size, bool be, u32 prec, u32 off, F fn) {
    for (int b = (int)((off + prec - 1) / 8); b >= (int)(off / 8); b--) {
        int lo = std::max<int>(off, 8 * b), hi = std::min<int>(off + prec, 8 * b + 8);
        fn(be ? size - 1 - b : memsz(b), hi - lo, lo - 8 * b);
    }
}

static size_t nbitSize(const std::vector<u32>& cd, u64& n) {
    if (cd.size() < 5) {
        fail("N-bit filter parameters are incomplete");
    }
    n = cd[2];
    size_t size = cd[4];
    if (!size || n > kMaxChunk / size) {
        fail("bad N-bit filter parameters");
    }
    return size;
}

static void nbitDecode(const std::vector<u32>& cd, Bytes& buf, size_t expect) {
    if (cd.size() > 1 && cd[1]) {
        return;
    }
    u64 n;
    size_t size = nbitSize(cd, n);
    if (n > 8 * (u64)buf.size()) {          // at least a bit each
        fail("packed chunk is too short");
    }
    if (expect && n * size > expect) {
        fail("a packed chunk holds more than a chunk of the dataset");
    }
    Bytes out(memsz((u64)n * size), 0);
    BitIn in(buf.data(), buf.data() + buf.size());
    for (u64 i = 0; i < n; i++) {
        u8* o = &out[memsz(i) * size];
        NBit w(cd);
        w.walk(0, size, [&](size_t sz, bool be, u32 prec, u32 off, size_t at) {
            eachByte(sz, be, prec, off, [&](size_t b, int nb, int sh) {
                o[at + b] = (u8)(in.get(nb) << sh);
            });
        }, [&](size_t sz, size_t at) {
            for (size_t b = 0; b < sz; b++) {
                o[at + b] = (u8)in.get(8);
            }
        });
    }
    buf.swap(out);
}

static void nbitEncode(const std::vector<u32>& cd, Bytes& buf) {
    if (cd.size() > 1 && cd[1]) {
        return;
    }
    u64 n;
    size_t size = nbitSize(cd, n);
    if (n * size != buf.size()) {
        fail("the N-bit filter has to come before filters that change the size");
    }
    Bytes out;
    out.reserve(buf.size() + 1);
    BitOut bits(out);
    for (u64 i = 0; i < n; i++) {
        const u8* s = &buf[memsz(i) * size];
        NBit w(cd);
        w.walk(0, size, [&](size_t sz, bool be, u32 prec, u32 off, size_t at) {
            eachByte(sz, be, prec, off, [&](size_t b, int nb, int sh) {
                bits.put(s[at + b] >> sh, nb);
            });
        }, [&](size_t sz, size_t at) {
            for (size_t b = 0; b < sz; b++) {
                bits.put(s[at + b], 8);
            }
        });
    }
    bits.finish();
    buf.swap(out);
}

/* ---------------------------------------------------------------- scale-offset */
/* parameters: method (0 decimal scaling of floats, 2 integers), digits or bits, elements per
 * chunk, class (0 integer, 1 float), size, signed, big-endian, whether there is a fill value,
 * and the value (12 words). A chunk starts with the number of bits (4 bytes), the size of the
 * minimum (1 byte, 8), the minimum (8 bytes) and 8 unused bytes. With a fill value the code of
 * all ones stands for it. */
static const size_t SO_HEAD = 21;

struct ScaleOffset {
    int digits;
    u64 n;
    bool flt, sign, be, hasfill;
    size_t size;
    u64 fill;
    explicit ScaleOffset(const std::vector<u32>& cd) {
        if (cd.size() < 10) {
            fail("scale-offset filter parameters are incomplete");
        }
        digits = (int)cd[1];
        n = cd[2];
        flt = cd[3] == 1;
        size = cd[4];
        sign = cd[5] == 1;
        be = cd[6] == 1;
        hasfill = cd[7] == 1;
        if ((size != 1 && size != 2 && size != 4 && size != 8) || cd[3] > 1 || (flt && size < 4) || n > kMaxChunk / size
                || cd[0] != (flt ? 0u : 2u)) {
            fail("unsupported scale-offset filter parameters");
        }
        fill = ((u64)cd[9] << 32 | cd[8]) & mask();
    }
    u64 mask() const {
        return size == 8 ? ~0ull : (1ull << (8 * size)) - 1;
    }
    u64 load(const u8* p) const {
        u64 v = 0;
        for (size_t b = 0; b < size; b++) {
            v = v << 8 | p[be ? b : size - 1 - b];
        }
        return v;
    }
    void store(u8* p, u64 v) const {
        for (size_t b = 0; b < size; b++, v >>= 8) {
            p[be ? size - 1 - b : b] = (u8)v;
        }
    }
    i64 extend(u64 v) const {                   // of a signed integer
        int s = 64 - 8 * (int)size;
        return (i64)(v << s) >> s;
    }
};

template<class T, class B> static T asReal(u64 v) {
    B b = (B)v;
    T t;
    memcpy(&t, &b, sizeof(t));
    return t;
}
template<class T, class B> static u64 asBits(T t) {
    B b;
    memcpy(&b, &t, sizeof(b));
    return b;
}

static void soDecode(const std::vector<u32>& cd, Bytes& buf, size_t expect) {
    ScaleOffset s(cd);
    if (buf.size() < SO_HEAD) {
        fail("scale-offset chunk is too short");
    }
    const u32 bits = (u32)getle(buf.data(), 4);
    const u64 low = getle(&buf[5], std::min<int>(8, buf[4]));
    const u64 body = buf.size() - SO_HEAD;
    if (bits > 8 * s.size || (bits && s.n > 8 * body / bits)) {
        fail("scale-offset chunk is too short");
    }
    if (expect && (u64)s.n * s.size > expect) {
        fail("a packed chunk holds more than a chunk of the dataset");
    }
    Bytes out(memsz((u64)s.n * s.size));
    const bool raw = bits == 8 * s.size;        // values that did not fit fewer bits, little-endian
    const u64 ones = bits && !raw ? (1ull << bits) - 1 : 0;
    const double scale = std::pow(10.0, s.digits);
    BitIn in(buf.data() + SO_HEAD, buf.data() + buf.size());
    for (u64 i = 0; i < s.n; i++) {
        u64 v;
        if (raw) {
            v = getle(&buf[SO_HEAD + memsz(i) * s.size], (int)s.size);
        } else {
            v = bits ? in.get((int)bits) : 0;
            if (s.hasfill && bits && v == ones) {
                v = s.fill;
            } else if (!s.flt) {
                v += low;
            } else if (s.size == 4) {
                v = asBits<float, u32>((float)(i64)v / (float)scale + asReal<float, u32>(low));
            } else {
                v = asBits<double, u64>((double)(i64)v / scale + asReal<double, u64>(low));
            }
        }
        s.store(&out[memsz(i) * s.size], v);
    }
    buf.swap(out);
}

/* codes of scaled floats; false when they need all the bits (or are not finite) */
template<class T, class B> static bool soScale(const ScaleOffset& s, std::vector<u64>& v, std::vector<char>& isfill, u64& low, u64& top) {
    const T p = (T)std::pow(10.0, s.digits);
    T lo = 0, hi = 0;
    bool any = false;
    for (size_t i = 0; i < v.size(); i++) {
        if (isfill[i]) {
            continue;
        }
        T x = asReal<T, B>(v[i]);
        if (!std::isfinite(x) || !std::isfinite(x * p)) {
            return false;
        }
        lo = any ? std::min(lo, x) : x;
        hi = any ? std::max(hi, x) : x;
        any = true;
    }
    if (!((double)(hi * p - lo * p) < std::ldexp(1.0, 8 * (int)sizeof(T) - 2))) {
        return false;
    }
    top = 0;
    for (size_t i = 0; i < v.size(); i++)
        if (!isfill[i]) {
            v[i] = (u64)std::llround(asReal<T, B>(v[i]) * p - lo * p);
            top = std::max(top, v[i]);
        }
    low = asBits<T, B>(lo);
    return true;
}

static void soEncode(const std::vector<u32>& cd, Bytes& buf) {
    ScaleOffset s(cd);
    if (s.n * s.size != buf.size()) {
        fail("the scale-offset filter has to come before filters that change the size");
    }
    std::vector<u64> v(memsz(s.n)), orig;
    std::vector<char> isfill(v.size());
    for (size_t i = 0; i < v.size(); i++) {
        v[i] = s.load(&buf[i * s.size]);
        isfill[i] = s.hasfill && v[i] == s.fill;
    }
    orig = v;
    u64 low = 0, top = 0;                       // the minimum, the largest code
    bool packed = true;
    if (s.flt) {
        packed = s.size == 4 ? soScale<float, u32>(s, v, isfill, low, top) : soScale<double, u64>(s, v, isfill, low, top);
    } else {
        const u64 flip = s.sign ? 1ull << 63 : 0;   // makes signed values compare as unsigned
        u64 lo = ~0ull, hi = 0;
        for (size_t i = 0; i < v.size(); i++) {
            if (s.sign) {
                v[i] = (u64)s.extend(v[i]);
            }
            if (!isfill[i]) {
                lo = std::min(lo, v[i] ^ flip);
                hi = std::max(hi, v[i] ^ flip);
            }
        }
        if (lo <= hi) {
            low = lo ^ flip;
            top = hi - lo;
        }
        for (size_t i = 0; i < v.size(); i++) {
            v[i] -= low;
        }
    }
    int bits = 8 * (int)s.size;
    if (packed) {
        const u64 last = s.hasfill ? (top == ~0ull ? top : top + 1) : top;   // the largest code used
        bits = std::min(bits, log2floor(last) + 1);
        if (!s.flt && s.digits > 0) {
            bits = std::min(8 * (int)s.size, s.digits);
        }
    }
    const bool raw = bits == 8 * (int)s.size;
    Bytes out;
    out.reserve(SO_HEAD + buf.size() + 1);
    out.resize(SO_HEAD, 0);
    putle(&out[0], (u64)bits, 4);
    out[4] = 8;
    if (raw) {
        out.resize(SO_HEAD + buf.size());
        for (size_t i = 0; i < v.size(); i++) {
            putle(&out[SO_HEAD + i * s.size], orig[i], (int)s.size);
        }
    } else {
        putle(&out[5], low, 8);
        BitOut w(out);
        for (size_t i = 0; i < v.size() && bits; i++) {
            w.put(isfill[i] ? ~0ull : v[i], bits);
        }
        w.finish();
    }
    buf.swap(out);
}

/* ---------------------------------------------------------------- LZF */
/* A control byte below 32 is followed by that many literal bytes plus one. Otherwise its top
 * three bits (7: plus the next byte) are a match length minus two, and its low five bits and
 * the byte after are the distance minus one. */
static void lzfDecode(const std::vector<u32>& cd, Bytes& buf, size_t expect) {
    const u64 limit = std::max<u64>(expect, cd.size() > 2 ? cd[2] : 0);
    Bytes out;
    out.reserve((size_t)std::min<u64>(limit, 64 * (u64)buf.size() + 64));
    const u8* p = buf.data(), *e = p + buf.size();
    while (p < e) {
        unsigned c = *p++;
        if (c < 32) {
            size_t n = c + 1;
            if (memsz(e - p) < n) {
                fail("LZF data is truncated");
            }
            out.insert(out.end(), p, p + n);
            p += n;
        } else {
            size_t n = c >> 5;
            if (n == 7) {
                if (p >= e) {
                    fail("LZF data is truncated");
                }
                n += *p++;
            }
            if (p >= e) {
                fail("LZF data is truncated");
            }
            size_t dist = (memsz(c & 31) << 8 | *p++) + 1;
            if (dist > out.size()) {
                fail("LZF data is corrupt");
            }
            for (n += 2; n; n--) {
                out.push_back(out[out.size() - dist]);
            }
        }
        if (limit && out.size() > limit) {
            fail("LZF data is larger than its chunk");
        }
    }
    buf.swap(out);
}

static bool lzfEncode(Bytes& buf) {
    const size_t n = buf.size(), MAXDIST = 8192, MAXLEN = 264, NONE = (size_t) - 1;
    std::vector<size_t> seen(1 << 14, NONE);    // where a hash of three bytes was last seen
    Bytes out;
    out.reserve(n);
    size_t i = 0, lit = 0;                      // lit: the first literal not written yet
    auto literals = [&](size_t to) {
        while (lit < to) {
            size_t k = std::min<size_t>(32, to - lit);
            out.push_back((u8)(k - 1));
            out.insert(out.end(), &buf[lit], &buf[lit] + k);
            lit += k;
        }
    };
    while (i + 2 < n) {
        u32 h = (((u32)buf[i] << 16 | (u32)buf[i + 1] << 8 | buf[i + 2]) * 2654435761u) >> 18;
        size_t at = seen[h];
        seen[h] = i;
        if (at == NONE || i - at > MAXDIST || buf[at] != buf[i] || buf[at + 1] != buf[i + 1] || buf[at + 2] != buf[i + 2]) {
            i++;
            continue;
        }
        size_t len = 3;
        while (len < MAXLEN && i + len < n && buf[at + len] == buf[i + len]) {
            len++;
        }
        literals(i);
        size_t dist = i - at - 1, l = len - 2;
        out.push_back((u8)(std::min<size_t>(l, 7) << 5 | dist >> 8));
        if (l >= 7) {
            out.push_back((u8)(l - 7));
        }
        out.push_back((u8)dist);
        i += len;
        lit = i;
        if (out.size() >= n) {
            return false;
        }
    }
    literals(n);
    if (out.size() >= n) {
        return false;
    }
    buf.swap(out);
    return true;
}

/* ---------------------------------------------------------------- entry points */
bool builtinFilter(u16 id) {
    return id == F_NBIT || id == F_SCALEOFFSET || id == F_LZF;
}

void filterParams(Filter& f, const Type& t, u64 nelem, const Bytes& fill) {
    if (f.id == 2) {
        f.cd.assign(1, (u32)t.size);
    } else if (f.id == F_LZF) {
        f.name = "lzf";
        f.cd.assign(1, 4);                      // the revisions of the filter and of the format
        f.cd.push_back(0x105);
        f.cd.push_back((u32)(nelem * t.size));
    } else if (f.id == F_NBIT) {
        f.cd.assign(3, 0);
        f.cd[1] = nbitParams(t, f.cd) ? 0 : 1;
        f.cd[0] = (u32)f.cd.size();
        f.cd[2] = (u32)nelem;
    } else if (f.id == F_SCALEOFFSET) {
        const u32 method = f.cd.empty() ? 2 : f.cd[0], arg = f.cd.size() < 2 ? 0 : f.cd[1];
        const bool flt = t.cls == T_FLOAT;
        const bool whole = t.prec == 8 * t.size && !t.bitoff;
        if (!(t.cls == T_INT && t.size <= 8 && (t.size & (t.size - 1)) == 0 && whole)
                && !(flt && ((t.size == 4 && t.esize == 8) || (t.size == 8 && t.esize == 11)))) {
            fail("the scale-offset filter works on integers and 32- and 64-bit floats, not on %s", t.desc().c_str());
        }
        if (method != (flt ? 0u : 2u)) {
            fail(flt ? "floats need the decimal scaling method of the scale-offset filter"
                 : "integers need the integer method of the scale-offset filter");
        }
        f.cd.assign(20, 0);
        f.cd[0] = method;
        f.cd[1] = arg;
        f.cd[2] = (u32)nelem;
        f.cd[3] = flt ? 1 : 0;
        f.cd[4] = (u32)t.size;
        f.cd[5] = !flt && t.sign ? 1 : 0;
        f.cd[6] = t.be ? 1 : 0;
        f.cd[7] = 1;                            // a fill value that was not set is zero
        if (fill.size() == t.size) {
            Bytes b(fill);
            if (t.be) {
                std::reverse(b.begin(), b.end());
            }
            u64 v = getle(b.data(), (int)b.size());
            f.cd[8] = (u32)v;
            f.cd[9] = (u32)(v >> 32);
        }
    }
}

void decodeBuiltin(const Filter& f, Bytes& buf, size_t expect) {
    if (f.id == F_NBIT) {
        nbitDecode(f.cd, buf, expect);
    } else if (f.id == F_SCALEOFFSET) {
        soDecode(f.cd, buf, expect);
    } else {
        lzfDecode(f.cd, buf, expect);
    }
}

bool encodeBuiltin(const Filter& f, Bytes& buf) {
    if (f.id == F_NBIT) {
        nbitEncode(f.cd, buf);
    } else if (f.id == F_SCALEOFFSET) {
        soEncode(f.cd, buf);
    } else {
        return lzfEncode(buf);
    }
    return true;
}

} // namespace nh5
