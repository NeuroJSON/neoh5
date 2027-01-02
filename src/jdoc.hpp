/*
 * NeoH5 - the parts of a JData document in BJData that its reader and its writer share
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#ifndef NEOH5_JDOC_HPP
#define NEOH5_JDOC_HPP

#include "jdata.hpp"
#include "jdai/codec.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace nh5 {

namespace codec = jdai::codec;

static const int kMaxDepth = 256;                   // nested containers, as a damaged file may chain
static const u64 kHeap = 1ull << 62;                // jdHeap: a text made here, not one in the file

/* a value: its marker, and the place right after it (or after nothing, in a typed container) */
struct Ref {
    u64 at = 0;
    char m = 0;
};

/* the head of a container */
struct Head {
    char type = 0;              // of every element ('{' : records, by the schema at schema)
    u64 schema = 0;
    bool counted = false;
    u64 count = 0;
    std::vector<u64> dims;      // as given; one number: one dimension
    bool col = false;           // column-major
    u64 data = 0;               // the first element
};

struct JFile {
    const u8* p = nullptr;
    u64 n = 0;
    Bytes own;                  // the file, where it cannot be mapped
    Ref doc;
    u64 after = 0;              // the end of the document, once looked for
    std::vector<Ref> roots;     // the records after it
    struct Info {
        char m;
        std::string path;
    };
    std::map<u64, Info> info;   // the values met so far
    std::vector<Bytes> heap;
    std::mutex mtx;
};

/* ---------------------------------------------------------------- BJData */
static inline int width(char m) {
    switch (m) {
        case 'U':
        case 'i':
        case 'B':
        case 'C':
            return 1;
        case 'u':
        case 'I':
        case 'h':
            return 2;
        case 'l':
        case 'm':
        case 'd':
            return 4;
        case 'L':
        case 'M':
        case 'D':
            return 8;
        default:
            return 0;
    }
}
static inline bool isInt(char m) {
    return m && strchr("UiuIlmLM", m);
}
static inline bool isNum(char m) {
    return isInt(m) || (m && strchr("hdD", m));
}

struct Bj {
    const u8* p;
    u64 n;
    explicit Bj(const JFile& j) : p(j.p), n(j.n) {}

    void need(u64 at, u64 k) const {
        if (at > n || k > n - at) {
            fail("truncated BJData");
        }
    }
    char noops(u64& at) const {                     // the next byte that is not a no-op, not taken
        while (at < n && p[at] == 'N') {
            at++;
        }
        need(at, 1);
        return (char)p[at];
    }
    char mark(u64& at) const {
        char m = noops(at);
        at++;
        return m;
    }
    i64 intAt(u64 at, char m) const {
        const int w = width(m);
        need(at, w);
        const u64 v = getle(p + at, w);
        switch (m) {
            case 'i':
                return (int8_t)v;
            case 'I':
                return (int16_t)v;
            case 'l':
                return (int32_t)v;
            default:
                return (i64)v;
        }
    }
    u64 size(u64& at) const {                       // a length or count, with its marker
        if (at + 1 < n && p[at] == 'U') {
            at += 2;
            return p[at - 1];
        }
        const char m = mark(at);
        if (!isInt(m)) {
            fail("BJData: a length is not an integer");
        }
        const i64 v = intAt(at, m);
        if (v < 0) {
            fail("BJData: a negative length");
        }
        at += width(m);
        return (u64)v;
    }
    std::string text(u64& at) const {               // length and bytes, as in a key or after S
        const u64 k = size(at);
        need(at, k);
        std::string s((const char*)p + at, (size_t)k);
        at += k;
        return s;
    }
    /* elements of a counted container: each takes a byte or more */
    static u64 product(const std::vector<u64>& d, u64 lim) {
        u64 v = 1;
        for (size_t i = 0; i < d.size(); i++) {
            if (d[i] && v > lim / d[i]) {
                fail("BJData: an array is larger than its file");
            }
            v *= d[i];
        }
        return v;
    }
    void dims(u64& at, Head& h, int depth = 0) const {      // after '[' of a dimension list
        if (depth > 2) {
            fail("BJData: bad dimensions");
        }
        char t = 0;
        i64 cnt = -1;
        if (noops(at) == '$') {
            at++;
            need(at, 1);
            t = (char)p[at++];
            if (!isInt(t) || noops(at) != '#') {
                fail("BJData: bad dimensions");
            }
        }
        if (noops(at) == '#') {
            at++;
            cnt = (i64)size(at);
        }
        for (i64 k = 0; cnt < 0 || k < cnt; k++) {
            char m = t;
            if (!t) {
                m = mark(at);
                if (m == ']' && cnt < 0) {
                    break;
                }
            }
            if (m == '[' && k == 0 && !h.col) {
                h.col = true;                       // the dimensions inside an array of one
                dims(at, h, depth + 1);
                if (cnt < 0 && mark(at) != ']') {
                    fail("BJData: bad dimensions");
                }
                if (cnt > 1) {
                    fail("BJData: bad dimensions");
                }
                return;
            }
            if (!isInt(m)) {
                fail("BJData: bad dimensions");
            }
            const i64 v = intAt(at, m);
            at += width(m);
            if (v < 0 || h.dims.size() >= 64) {
                fail("BJData: bad dimensions");
            }
            h.dims.push_back((u64)v);
        }
    }
    Head head(u64 at) const {                       // after '[' or '{'
        Head h;
        if (noops(at) == '$') {
            at++;
            need(at, 1);
            h.type = (char)p[at++];
            if (h.type == '{') {
                h.schema = at;
                skipSchema(at, 0);
            } else if (!width(h.type) && !strchr("SHETFZ[", h.type)) {
                fail("BJData: bad element type");
            }
            if (noops(at) != '#') {
                fail("BJData: a typed container without a count");
            }
        }
        if (noops(at) == '#') {
            at++;
            h.counted = true;
            u64 q = at;
            if (mark(q) == '[') {
                at = q;
                dims(at, h);
            } else {
                h.dims.push_back(size(at));
            }
            h.count = product(h.dims, n);
            need(at, h.count ? 1 : 0);
        }
        h.data = at;
        return h;
    }
    /* past a schema: names with types, no values */
    void skipSpec(u64& at, int depth) const {
        const char m = mark(at);
        if (width(m) || m == 'T' || m == 'Z') {
            return;
        }
        if (m == 'S' || m == 'H') {
            size(at);
        } else if (m == '{') {
            skipSchema(at, depth + 1);
        } else if (m == '[' && noops(at) == '$') {
            at++;
            need(at, 1);
            const char t = (char)p[at++];
            if (t == 'S' || t == 'H') {
                if (mark(at) != '#') {
                    fail("BJData: bad schema");
                }
                for (u64 k = size(at); k > 0; k--) {
                    text(at);
                }
            } else if (!isInt(t) || mark(at) != ']') {
                fail("BJData: bad schema");
            }
        } else if (m == '[' && depth < kMaxDepth) {
            while (noops(at) != ']') {
                skipSpec(at, depth + 1);
            }
            at++;
        } else {
            fail("BJData: bad schema");
        }
    }
    void skipSchema(u64& at, int depth) const {
        if (depth > kMaxDepth) {
            fail("BJData: nested too deeply");
        }
        while (noops(at) != '}') {
            text(at);
            skipSpec(at, depth);
        }
        at++;
    }
    u64 skipRecords(const Head& h, bool obj) const;
    /* the end of a value */
    u64 skip(Ref r, int depth = 0) const {
        u64 at = r.at;
        if (const int w = width(r.m)) {
            need(at, w);
            return at + w;
        }
        switch (r.m) {
            case 'Z':
            case 'T':
            case 'F':
                return at;
            case 'S':
            case 'H': {
                const u64 k = size(at);
                need(at, k);
                return at + k;
            }
            case 'E': {
                size(at);
                const u64 k = size(at);
                need(at, k);
                return at + k;
            }
            case '[':
            case '{':
                break;
            default:
                fail("BJData: unknown type marker 0x%02x", (unsigned)(u8)r.m);
        }
        if (depth > kMaxDepth) {
            fail("BJData: nested too deeply");
        }
        const Head h = head(at);
        if (h.type == '{') {
            return skipRecords(h, r.m == '{');
        }
        if (r.m == '[' && width(h.type)) {
            need(h.data, 0);
            if (h.count > (n - h.data) / width(h.type)) {
                fail("truncated BJData");
            }
            return h.data + h.count * width(h.type);
        }
        u64 end = 0;
        each(r, h, [&](const std::string&, u64, Ref c) {
            return end = skip(c, depth + 1);
        }, &end);
        return end;
    }
    /* each member or item: fn(name, index, value) returns its end, or 0 when it did not look for it.
     * last: the end of the container; start: where the member or item begins, set before each call */
    template<class F> void each(Ref r, const Head& h, F fn, u64* last = nullptr, u64* start = nullptr) const {
        const bool obj = r.m == '{';
        u64 at = h.data;
        std::string key;
        for (u64 k = 0; !h.counted || k < h.count; k++) {
            if (!h.counted && noops(at) == (obj ? '}' : ']')) {
                at++;
                break;
            }
            if (start) {
                if (!h.type || obj) {
                    noops(at);
                }
                *start = at;
            }
            if (obj) {
                noops(at);
                key = text(at);
            }
            Ref c;
            c.m = h.type ? h.type : mark(at);
            c.at = at;
            const u64 e = fn(key, k, c);
            at = e ? e : skip(c);
        }
        if (last) {
            *last = at;
        }
    }
    bool nextRoot(u64& at, Ref& r) const {
        while (at < n && p[at] == 'N') {
            at++;
        }
        if (at >= n) {
            return false;
        }
        r.m = mark(at);
        r.at = at;
        return true;
    }
};

/* ---------------------------------------------------------------- types and bytes */
static inline TypeP markType(char m) {
    switch (m) {
        case 'i':
            return mkint(1, true);
        case 'U':
        case 'B':
            return mkint(1, false);
        case 'I':
            return mkint(2, true);
        case 'u':
            return mkint(2, false);
        case 'l':
            return mkint(4, true);
        case 'm':
            return mkint(4, false);
        case 'L':
            return mkint(8, true);
        case 'M':
            return mkint(8, false);
        case 'h':
            return mkfloat(2);
        case 'd':
            return mkfloat(4);
        case 'D':
            return mkfloat(8);
        case 'C':
            return mkstr(1, false, 1);
        default:
            return TypeP();
    }
}
static inline std::string lower(std::string s) {
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] >= 'A' && s[i] <= 'Z') {
            s[i] = (char)(s[i] + 32);
        }
    }
    return s;
}
static inline char nameMark(const std::string& s) {        // _ArrayType_
    static const char* const names[][2] = {
        {"uint8", "U"}, {"int8", "i"}, {"uint16", "u"}, {"int16", "I"}, {"uint32", "m"}, {"int32", "l"}, {"uint64", "M"},
        {"int64", "L"}, {"half", "h"}, {"float16", "h"}, {"single", "d"}, {"float32", "d"}, {"double", "D"}, {"float64", "D"},
        {"byte", "B"}, {"char", "C"}, {"logical", "T"}
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (s == names[i][0]) {
            return names[i][1][0];
        }
    return 0;
}
static inline TypeP boolType() {                           // as h5py and PyTables store logical values
    TypeP t(new Type());
    t->cls = T_ENUM;
    t->size = 1;
    t->base = mkint(1, true);
    const char* const names[] = {"FALSE", "TRUE"};
    for (int i = 0; i < 2; i++) {
        t->fields.push_back(Field{names[i], 0, TypeP()});
        t->evals.push_back(Bytes(1, (u8)i));
    }
    return t;
}
static inline TypeP pairType(const TypeP& part) {          // complex numbers, as h5py stores them
    TypeP t(new Type());
    t->cls = T_COMPOUND;
    t->size = part->size * 2;
    t->fields.push_back(Field{"r", 0, part});
    t->fields.push_back(Field{"i", part->size, part});
    return t;
}
static inline TypeP textType() {
    return fileLayout(mkstr(8, true, 0, 1));
}
static inline void putId(u8* d, u64 len, u64 at, u64 bytes) {
    if (len >> 32 || bytes >> 32) {
        fail("a text or list of 4 GiB or more");
    }
    putle(d, len, 4);
    putle(d + 4, at, 8);
    putle(d + 12, bytes, 4);
}
static inline Shape shapeOf(const std::vector<u64>& dims, bool scalar) {
    Shape s;
    s.cls = scalar ? 1 : 2;
    if (!scalar) {
        s.dims = s.maxdims = dims;
    }
    return s;
}
static inline u64 numel(const std::vector<u64>& d) {
    return Bj::product(d, 1ull << 48);
}
static inline std::vector<u64> strides(const std::vector<u64>& d, bool col) {
    std::vector<u64> s(d.size());
    u64 k = 1;
    for (size_t i = 0; i < d.size(); i++) {
        const size_t j = col ? i : d.size() - 1 - i;
        s[j] = k;
        k *= d[j];
    }
    return s;
}
template<int N> static void moveRun(const u8* s, u64 ss, u8* d, u64 ds, u64 n) {
    for (u64 i = 0; i < n; i++, s += ss, d += ds) {
        memcpy(d, s, N);
    }
}
static inline void moveRun(const u8* s, u64 ss, u8* d, u64 ds, u64 n, size_t es) {
    switch (es) {
        case 1:
            return moveRun<1>(s, ss, d, ds, n);
        case 2:
            return moveRun<2>(s, ss, d, ds, n);
        case 4:
            return moveRun<4>(s, ss, d, ds, n);
        case 8:
            return moveRun<8>(s, ss, d, ds, n);
        case 16:
            return moveRun<16>(s, ss, d, ds, n);
        default:
            for (u64 i = 0; i < n; i++) {
                memcpy(d + i * ds, s + i * ss, es);
            }
    }
}
/* a box of n elements from one layout to another (strides in elements). The last dimension is the
 * inner loop; the first one, the fastest of column-major data, is cut in blocks for the cache */
static inline void copyBox(const u8* s, const std::vector<u64>& ss, u8* d, const std::vector<u64>& ds, const std::vector<u64>& n, size_t es) {
    const size_t r = n.size();
    if (!numel(n)) {
        return;
    }
    if (r == 0) {
        memcpy(d, s, es);
        return;
    }
    if (r == 1) {
        moveRun(s, ss[0] * es, d, ds[0] * es, n[0], es);
        return;
    }
    const size_t z = r - 1;
    if (ss[z] == 1 && ds[z] == 1) {
        std::vector<u64> c(r, 0);
        for (;;) {
            u64 so = 0, o = 0;
            for (size_t i = 0; i < z; i++) {
                so += c[i] * ss[i];
                o += c[i] * ds[i];
            }
            memcpy(d + o * es, s + so * es, (size_t)(n[z] * es));
            size_t k = z;
            while (k > 0 && ++c[k - 1] == n[k - 1]) {
                c[--k] = 0;
            }
            if (!k) {
                return;
            }
        }
    }
    const u64 B = 32;
    std::vector<u64> c(r, 0);
    for (;;) {                                      // over the dimensions between the first and the last
        u64 so = 0, o = 0;
        for (size_t i = 1; i < z; i++) {
            so += c[i] * ss[i];
            o += c[i] * ds[i];
        }
        for (u64 a = 0; a < n[0]; a += B)
            for (u64 b = 0; b < n[z]; b += B)
                for (u64 i = a; i < std::min(n[0], a + B); i++) {
                    moveRun(s + (so + i * ss[0] + b * ss[z]) * es, ss[z] * es, d + (o + i * ds[0] + b * ds[z]) * es, ds[z] * es, std::min(B, n[z] - b), es);
                }
        size_t k = z;
        while (k > 1 && ++c[k - 1] == n[k - 1]) {
            c[--k] = 0;
        }
        if (k <= 1) {
            return;
        }
    }
}
static inline Bytes toRows(const u8* s, const std::vector<u64>& dims, bool col, size_t es) {
    Bytes b((size_t)(numel(dims) * es));
    copyBox(s, strides(dims, col), b.data(), strides(dims, false), dims, es);
    return b;
}
/* real parts, then imaginary parts -> pairs */
static inline Bytes joinPlanes(const u8* s, u64 n, size_t es) {
    Bytes b((size_t)(2 * n * es));
    moveRun(s, es, b.data(), 2 * es, n, es);
    moveRun(s + n * es, es, b.data() + es, 2 * es, n, es);
    return b;
}
static inline Bytes converted(const Type& from, const u8* s, const Type& to, u64 n) {
    Bytes b((size_t)(n * to.size));
    Conv c;
    c.run(from, s, to, b.data(), (size_t)n);
    return b;
}

/* ---------------------------------------------------------------- codecs */
static inline Bytes unbase64(const u8* p, u64 n) {
    Bytes b;
    b.reserve((size_t)(n / 4 * 3));
    u32 v = 0;
    int k = 0;
    for (u64 i = 0; i < n && p[i] != '='; i++) {
        const u8 c = p[i];
        int x = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (x < 0) {
            continue;
        }
        v = (v << 6) | (u32)x;
        if (++k == 4) {
            b.push_back((u8)(v >> 16));
            b.push_back((u8)(v >> 8));
            b.push_back((u8)v);
            k = 0;
        }
    }
    if (k > 1) {
        v <<= 6 * (4 - k);
        b.push_back((u8)(v >> 16));
        if (k == 3) {
            b.push_back((u8)(v >> 8));
        }
    }
    return b;
}

/* how the bytes of an array, or of each of its chunks, were encoded */
struct Coding {
    std::vector<std::string> names;
    i64 shuffle = 0;
    bool big = false;
    size_t es = 1;              // of the numbers, for the byte order

    Bytes decode(const u8* p, u64 n, u64 expect) const {
        Bytes b;
        try {
            for (size_t i = 0; i < names.size(); i++) {
                const std::string& c = names[i];
                const u64 lim = i + 1 == names.size() ? expect : 0;
                Bytes o;
                if (c == "zlib") {
                    o = codec::zlib_decompress(p, (size_t)n, (size_t)lim);
                } else if (c == "gzip") {
                    o = codec::gzip_decompress(p, (size_t)n, (size_t)lim);
                } else if (c == "zstd") {
                    o = codec::zstd_decompress(p, (size_t)n, (size_t)lim);
                } else if (c == "base64") {
                    o = unbase64(p, n);
                } else if (c == "identity" || c.empty()) {
                    o.assign(p, p + n);
                } else {
                    fail("the compression '%s' is not available", c.c_str());
                }
                b.swap(o);
                p = b.data();
                n = b.size();
            }
        } catch (Error&) {
            throw;
        } catch (std::exception& e) {
            fail("damaged compressed data: %s", e.what());
        }
        if (b.size() != expect) {
            fail("compressed data of %llu bytes, not %llu", (unsigned long long)b.size(), (unsigned long long)expect);
        }
        if (shuffle > 1) {
            Bytes o(b);                             // (bytes after the last whole element stay)
            codec::unshuffle_bytes(b.data(), o.data(), b.size() / (size_t)shuffle, (size_t)shuffle);
            b.swap(o);
        } else if (shuffle < 0) {
            fail("bit-shuffled data are not supported");
        }
        if (big)
            for (size_t i = 0; i + es <= b.size(); i += es) {
                std::reverse(&b[i], &b[i] + es);
            }
        return b;
    }
};

/* ---------------------------------------------------------------- paths */
static inline std::string member(const std::string& base, const std::string& k) {
    if (!k.empty() && k.find_first_of(".[]'") == std::string::npos) {
        return base + "." + k;
    }
    std::string s = base + "['";
    for (size_t i = 0; i < k.size(); i++) {
        if (k[i] == '\'' || k[i] == '\\') {
            s += '\\';
        }
        s += k[i];
    }
    return s + "']";
}
static inline std::string item(const std::string& base, u64 i) {
    return base + "[" + std::to_string((unsigned long long)i) + "]";
}
/* the steps of a path that names one place; an index as its digits */
static inline bool steps(const std::string& s, std::vector<std::string>& out) {
    if (s.empty() || s[0] != '$') {
        return false;
    }
    size_t i = 1;
    while (i < s.size()) {
        std::string k;
        if (s[i] == '.') {
            const size_t j = std::min(s.size(), s.find_first_of(".[", i + 1));
            k = s.substr(i + 1, j - i - 1);
            if (k.empty() || k == "*") {
                return false;
            }
            i = j;
        } else if (s[i] == '[' && i + 1 < s.size() && (s[i + 1] == '\'' || s[i + 1] == '"')) {
            const char q = s[i + 1];
            size_t j = i + 2;
            for (; j < s.size() && s[j] != q; j++) {
                if (s[j] == '\\' && j + 1 < s.size()) {
                    j++;
                }
                k += s[j];
            }
            if (j + 1 >= s.size() || s[j + 1] != ']') {
                return false;
            }
            i = j + 2;
        } else if (s[i] == '[') {
            const size_t j = s.find(']', i);
            if (j == std::string::npos) {
                return false;
            }
            k = s.substr(i + 1, j - i - 1);
            if (k.empty() || k.find_first_not_of("0123456789") != std::string::npos) {
                return false;
            }
            i = j + 1;
        } else {
            return false;
        }
        out.push_back(k);
    }
    return true;
}
/* a member's name as the name of a link, which cannot hold '/' nor be empty or a dot */
static inline std::string linkName(const std::string& k) {
    if (k.empty()) {
        return "%";
    }
    if (k == ".") {
        return "%2E";
    }
    std::string s;
    for (size_t i = 0; i < k.size(); i++) {
        if (k[i] == '/') {
            s += "%2F";
        } else {
            s += k[i];
        }
    }
    return s;
}

/* ---------------------------------------------------------------- the document */
typedef std::shared_ptr<JArray> JArrayP;
typedef std::map<std::string, Ref> Fields;

struct Doc {
    File* f;
    JFile& j;
    Bj b;
    explicit Doc(File* f_) : f(f_), j(*f_->jd), b(*f_->jd) {}

    /* ------------------------------------------------ replacement records */
    bool stub(Ref r, u64& k) const {                // {"_DataReplace_": "$k"}
        if (r.m != '{') {
            return false;
        }
        const Head h = b.head(r.at);
        if (h.type || (h.counted && h.count != 1)) {
            return false;
        }
        u64 at = h.data;
        if (b.noops(at) == '}' || !isInt((char)b.p[at]) || b.text(at) != "_DataReplace_") {
            return false;
        }
        std::string v;
        if (b.mark(at) == 'S') {
            v = b.text(at);
        }
        if (v.size() < 2 || v.size() > 19 || v[0] != '$' || v.find_first_not_of("0123456789", 1) != std::string::npos) {
            fail("a bad _DataReplace_");
        }
        k = strtoull(v.c_str() + 1, nullptr, 10);
        return true;
    }
    Ref real(Ref r, const std::string& path) {      // the value a stub stands for
        u64 k;
        if (!stub(r, k)) {
            return r;
        }
        std::lock_guard<std::mutex> lk(j.mtx);
        if (!j.after) {
            u64 at = b.skip(j.doc);
            j.after = at;
            Ref q;
            while (b.nextRoot(at, q)) {
                j.roots.push_back(q);
                at = b.skip(q);
            }
        }
        if (k < 1 || k > j.roots.size()) {
            fail("the record replacing %s is missing", path.c_str());
        }
        const Ref rec = j.roots[(size_t)k - 1];
        std::string of;
        Ref v;
        if (rec.m == '{') {
            b.each(rec, b.head(rec.at), [&](const std::string & key, u64, Ref c) -> u64 {
                if (key == "_DataRecord_") {
                    v = c;
                } else if (key == "_DataInfo_" && c.m == '{') {
                    b.each(c, b.head(c.at), [&](const std::string & k2, u64, Ref c2) -> u64 {
                        u64 at = c2.at;
                        if (k2 == "_DataReplaces_" && c2.m == 'S') {
                            of = b.text(at);
                        }
                        return 0;
                    });
                }
                return 0;
            });
        }
        u64 again;
        if (!v.m || of != path || stub(v, again)) {
            fail("the record replacing %s is not its own", path.c_str());
        }
        return v;
    }
    /* ------------------------------------------------ small values */
    bool textOf(Ref r, std::string& s) const {
        u64 at = r.at;
        if (r.m == 'C') {                           // a text of one character may be written so
            b.need(at, 1);
            s.assign(1, (char)b.p[at]);
            return true;
        }
        if (r.m != 'S' && r.m != 'H') {
            return false;
        }
        s = b.text(at);
        return true;
    }
    bool truth(Ref r) const {
        return r.m == 'T' || (isInt(r.m) && b.intAt(r.at, r.m) != 0);
    }
    std::vector<u64> numbers(Ref r, const char* what) {
        std::vector<u64> v;
        auto add = [&](char m, u64 at) {
            i64 x = 0;
            if (isInt(m)) {
                x = b.intAt(at, m);
            } else if (m == 'd' || m == 'D') {
                double y;
                b.need(at, width(m));
                Conv().run(*markType(m), b.p + at, *nativeOf(mkfloat(8)), (u8*)&y, 1);
                x = y >= 0 && y < 9e15 ? (i64)y : -1;
            } else {
                x = -1;
            }
            if (x < 0 || v.size() >= 64) {
                fail("bad %s", what);
            }
            v.push_back((u64)x);
        };
        if (r.m != '[') {
            add(r.m, r.at);
            return v;
        }
        const Head h = b.head(r.at);
        if (width(h.type)) {
            for (u64 k = 0; k < h.count; k++) {
                add(h.type, h.data + k * width(h.type));
            }
        } else if (!h.type) {
            b.each(r, h, [&](const std::string&, u64, Ref c) -> u64 {
                add(c.m, c.at);
                return 0;
            });
        }
        return v;
    }
    /* members by name (the last of two of the same), stubs put through */
    Fields fields(Ref r, const std::string& path) {
        Fields m;
        b.each(r, b.head(r.at), [&](const std::string & k, u64, Ref c) -> u64 {
            m[k] = c;
            return 0;
        });
        for (auto it = m.begin(); it != m.end(); ++it) {
            it->second = real(it->second, member(path, it->first));
        }
        return m;
    }
    /* a value as JSON text, for attributes that have no HDF5 form */
    void json(Ref r, std::string& o, int depth = 0) const {
        u64 at = r.at;
        if (o.size() > 65536 || depth > 32) {
            o += "...";
            return;
        }
        char t[40];
        if (isInt(r.m)) {
            snprintf(t, sizeof(t), r.m == 'M' ? "%llu" : "%lld", (long long)b.intAt(at, r.m));
            o += t;
        } else if (isNum(r.m)) {
            double y;
            b.need(at, width(r.m));
            Conv().run(*markType(r.m), b.p + at, *nativeOf(mkfloat(8)), (u8*)&y, 1);
            snprintf(t, sizeof(t), "%.17g", y);
            o += t;
        } else if (r.m == 'S' || r.m == 'H') {
            const std::string s = b.text(at);
            o += '"';
            for (size_t i = 0; i < s.size(); i++) {
                if (s[i] == '"' || s[i] == '\\') {
                    o += '\\';
                    o += s[i];
                } else if ((u8)s[i] < 32) {
                    snprintf(t, sizeof(t), "\\u%04x", (unsigned)s[i]);
                    o += t;
                } else {
                    o += s[i];
                }
            }
            o += '"';
        } else if (r.m == 'T' || r.m == 'F' || r.m == 'Z') {
            o += r.m == 'T' ? "true" : r.m == 'F' ? "false" : "null";
        } else if (r.m == '[' || r.m == '{') {
            const Head h = b.head(r.at);
            if (h.type == '{') {
                o += "\"records\"";
                return;
            }
            o += r.m;
            b.each(r, h, [&](const std::string & k, u64 i, Ref c) -> u64 {
                if (o.size() <= 65536) {
                    o += i ? "," : "";
                    if (r.m == '{') {
                        o += "\"" + k + "\":";
                    }
                    json(c, o, depth + 1);
                }
                return 0;
            });
            o += r.m == '[' ? ']' : '}';
        } else {
            o += "null";
        }
    }

    /* ------------------------------------------------ arrays */
    JArrayP array(Ref r, const std::string& path, int depth = 0);       // null: a group
    JArrayP annotated(Ref r, const std::string& path, Fields& m, int depth);
    JArrayP chunks(const Coding& z, const std::vector<u64>& size, bool col, bool cpx, const TypeP& ft, size_t es, Ref data, Fields& m, const std::string& path, bool grows);
    Ref setting(Fields& m, const char* name);                           // of _DataInfo_
    JArrayP grown(JArrayP a, Fields& m);
    JArrayP records(Ref r, const Head& h);
    JArrayP enumeration(Ref keys, Ref values, const std::string& path, Fields& m, int depth);
    JArrayP list(Ref r, const Head& h, int depth);
    Bytes all(JArray& a);
    JArrayP fromRows(const TypeP& t, const Shape& s, const Bytes& v) {
        JArrayP a(new JArray());
        a->type = t;
        a->space = s;
        a->make = [v]() {
            return v;
        };
        a->stored = v.size();
        return a;
    }
    /* elements lying in the file in either order */
    JArrayP inFile(const TypeP& t, const std::vector<u64>& dims, bool scalar, bool col, u64 at) {
        JArrayP a(new JArray());
        a->type = t;
        a->space = shapeOf(dims, scalar);
        a->addr = at;
        const u64 n = scalar ? 1 : numel(dims);
        a->stored = n * t->size;
        b.need(at, a->stored);
        size_t wide = 0;
        for (size_t i = 0; i < a->space.dims.size(); i++) {
            wide += dims[i] > 1;
        }
        if (!col || wide < 2 || !n) {
            return a;
        }
        // column-major: read in blocks, each gathered from the columns it meets
        const u64 edge = wide == 2 ? 128 : wide == 3 ? 24 : 8;
        for (size_t i = 0; i < dims.size(); i++) {
            a->cdims.push_back(std::min(dims[i], edge));
        }
        const u8* base = b.p + at;
        const size_t es = t->size;
        const std::vector<u64> ss = strides(dims, true), cd = a->cdims;
        a->addr = UNDEF;
        a->tile = [base, es, ss, cd, dims](const std::vector<u64>& sc, Bytes & out) {
            u64 off = 0;
            std::vector<u64> ext(dims.size());
            for (size_t i = 0; i < dims.size(); i++) {
                off += sc[i] * cd[i] * ss[i];
                ext[i] = std::min(cd[i], dims[i] - sc[i] * cd[i]);
            }
            out.assign((size_t)(numel(cd) * es), 0);
            copyBox(base + off * es, ss, out.data(), strides(cd, false), ext, es);
            return true;
        };
        return a;
    }
};

inline Bytes Doc::all(JArray& a) {
    const u64 n = a.space.npoints();
    if (a.tile) {
        Bytes o((size_t)(n * a.type->size)), t;
        const std::vector<u64>& d = a.space.dims, & cd = a.cdims;
        std::vector<u64> sc(d.size(), 0), ext(d.size());
        const std::vector<u64> ds = strides(d, false), cs = strides(cd, false);
        while (n) {
            u64 off = 0;
            for (size_t i = 0; i < d.size(); i++) {
                off += sc[i] * cd[i] * ds[i];
                ext[i] = std::min(cd[i], d[i] - sc[i] * cd[i]);
            }
            if (!a.tile(sc, t)) {
                t.assign((size_t)(numel(cd) * a.type->size), 0);
            }
            copyBox(t.data(), cs, &o[(size_t)(off * a.type->size)], ds, ext, a.type->size);
            size_t k = d.size();
            while (k > 0 && ++sc[k - 1] * cd[k - 1] >= d[k - 1]) {
                sc[--k] = 0;
            }
            if (!k) {
                break;
            }
        }
        return o;
    }
    if (a.make) {
        return a.make();
    }
    b.need(a.addr, n * a.type->size);
    return Bytes(b.p + a.addr, b.p + a.addr + n * a.type->size);
}

/* ---- records: BJData's structure of arrays ---- */

/* the members of an object, for its writer: what was not changed is copied */
struct Original {
    u64 key = 0, at = 0, end = 0;                   // where the name begins, the value's address, its end
};
struct OriginalAttr {
    std::string name;
    u64 key = 0, end = 0;
    bool setting = false, json = false;             // json: shown as the JSON text in text
    Attr a;
    std::string text;
};
bool originals(File* f, u64 addr, std::map<std::string, Original>& o);      // by the links' names; whether it is a list
void originalAttrs(File* f, u64 addr, std::vector<OriginalAttr>& o);
bool sameAttr(File* f, const Attr& now, const OriginalAttr& was);
u64 jdEnd(File* f, u64 addr);                       // of the value at addr

} // namespace nh5
#endif
