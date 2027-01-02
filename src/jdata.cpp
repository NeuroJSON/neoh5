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

Bytes jdHeap(File*, u64, u32) {
    return Bytes();
}

void jdLoad(Dataset&) {
}

void jdReady(Dataset&) {
}

} // namespace nh5
#else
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
static int width(char m) {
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
static bool isInt(char m) {
    return m && strchr("UiuIlmLM", m);
}
static bool isNum(char m) {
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
     * last: the end of the container */
    template<class F> void each(Ref r, const Head& h, F fn, u64* last = nullptr) const {
        const bool obj = r.m == '{';
        u64 at = h.data;
        std::string key;
        for (u64 k = 0; !h.counted || k < h.count; k++) {
            if (!h.counted && noops(at) == (obj ? '}' : ']')) {
                at++;
                break;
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
static TypeP markType(char m) {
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
static std::string lower(std::string s) {
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] >= 'A' && s[i] <= 'Z') {
            s[i] = (char)(s[i] + 32);
        }
    }
    return s;
}
static char nameMark(const std::string& s) {        // _ArrayType_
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
static TypeP boolType() {                           // as h5py and PyTables store logical values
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
static TypeP pairType(const TypeP& part) {          // complex numbers, as h5py stores them
    TypeP t(new Type());
    t->cls = T_COMPOUND;
    t->size = part->size * 2;
    t->fields.push_back(Field{"r", 0, part});
    t->fields.push_back(Field{"i", part->size, part});
    return t;
}
static TypeP textType() {
    return fileLayout(mkstr(8, true, 0, 1));
}
static void putId(u8* d, u64 len, u64 at, u64 bytes) {
    if (len >> 32 || bytes >> 32) {
        fail("a text or list of 4 GiB or more");
    }
    putle(d, len, 4);
    putle(d + 4, at, 8);
    putle(d + 12, bytes, 4);
}
static Shape shapeOf(const std::vector<u64>& dims, bool scalar) {
    Shape s;
    s.cls = scalar ? 1 : 2;
    if (!scalar) {
        s.dims = s.maxdims = dims;
    }
    return s;
}
static u64 numel(const std::vector<u64>& d) {
    return Bj::product(d, 1ull << 48);
}
static std::vector<u64> strides(const std::vector<u64>& d, bool col) {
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
static void moveRun(const u8* s, u64 ss, u8* d, u64 ds, u64 n, size_t es) {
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
static void copyBox(const u8* s, const std::vector<u64>& ss, u8* d, const std::vector<u64>& ds, const std::vector<u64>& n, size_t es) {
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
static Bytes toRows(const u8* s, const std::vector<u64>& dims, bool col, size_t es) {
    Bytes b((size_t)(numel(dims) * es));
    copyBox(s, strides(dims, col), b.data(), strides(dims, false), dims, es);
    return b;
}
/* real parts, then imaginary parts -> pairs */
static Bytes joinPlanes(const u8* s, u64 n, size_t es) {
    Bytes b((size_t)(2 * n * es));
    moveRun(s, es, b.data(), 2 * es, n, es);
    moveRun(s + n * es, es, b.data() + es, 2 * es, n, es);
    return b;
}
static Bytes converted(const Type& from, const u8* s, const Type& to, u64 n) {
    Bytes b((size_t)(n * to.size));
    Conv c;
    c.run(from, s, to, b.data(), (size_t)n);
    return b;
}

/* ---------------------------------------------------------------- codecs */
static Bytes unbase64(const u8* p, u64 n) {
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
static std::string member(const std::string& base, const std::string& k) {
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
static std::string item(const std::string& base, u64 i) {
    return base + "[" + std::to_string((unsigned long long)i) + "]";
}
/* the steps of a path that names one place; an index as its digits */
static bool steps(const std::string& s, std::vector<std::string>& out) {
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
static std::string linkName(const std::string& k) {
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
    JArrayP chunks(const Coding& z, const std::vector<u64>& size, bool col, bool cpx, const TypeP& ft, size_t es, Ref data, Fields& m, const std::string& path);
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

Bytes Doc::all(JArray& a) {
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
    std::vector<u64> codes;
    auto inf = m.find("_DataInfo_");
    if (inf != m.end() && inf->second.m == '{') {
        b.each(inf->second, b.head(inf->second.at), [&](const std::string & k, u64, Ref c) -> u64 {
            if (k == ":enumCodes" && c.m == '[') {
                JArrayP a = list(c, b.head(c.at), 0);
                const Head h = b.head(c.at);
                if (width(h.type)) {
                    a = inFile(markType(h.type), h.dims, false, false, h.data);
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
    t->base = codes.empty() ? from : mkint(8, true);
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
        return v;
    }
    JArrayP a(new JArray());
    a->type = t;
    a->space = v->space;
    a->stored = v->stored;
    File* ff = f;
    a->make = [ff, v, from, codes]() {
        const Bytes raw = Doc(ff).all(*v);
        const u64 n = v->space.npoints();
        Bytes x = converted(*from, raw.data(), *mkint(8, true), n);
        for (size_t i = 0; i + 8 <= x.size(); i += 8) {
            const u64 k = getle(&x[i], 8);
            if (k >= 1 && k <= codes.size()) {
                putle(&x[i], codes[(size_t)k - 1], 8);
            }
        }
        return x;
    };
    return a;
}

/* ---- annotated arrays ---- */
JArrayP Doc::chunks(const Coding& z, const std::vector<u64>& size, bool col, bool cpx, const TypeP& ft, size_t es, Ref data, Fields& m, const std::string& path) {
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
        cd[i] = std::max<u64>(1, std::min(cd[i], size[i]));
    }
    std::vector<u64> grid(r);
    for (size_t i = 0; i < r; i++) {
        grid[i] = (size[i] + cd[i] - 1) / cd[i];
    }
    const u64 tiles = Bj::product(grid, b.n);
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
    a->places = [places, ff, r, tiles, pl, number, zp, grid](std::map<std::vector<u64>, Chunk>& o) {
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
                if (e.m == '[') {
                    const Head g = d.b.head(e.at);
                    q.addr = g.data;
                    q.size = g.count * width(g.type);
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
        if (per > 1 && n && !scalar) {
            a = chunks(z, size, col, cpx, ft, es, data, m, path);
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
        for (size_t i = 0; i < z.names.size(); i++) {
            Filter q;
            q.flags = 0;
            q.name = z.names[i];
            q.id = q.name == "zlib" || q.name == "gzip" ? 1 : q.name == "zstd" ? 32015 : 0;
            if (q.id == 1) {
                q.name = "deflate";
                q.cd.push_back(6);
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
        const bool one = numel(d) == 1;
        const u64 rows = numel(d);
        const Bytes t = all(*a);
        Bytes o((size_t)(rows * std::max<u64>(1, len)), 0);
        for (u64 i = 0; i < rows && len; i++) {
            memcpy(&o[(size_t)(i * len)], &t[(size_t)(i * len)], (size_t)len);
        }
        return fromRows(mkstr((size_t)std::max<u64>(1, len), false, 1, 1), shapeOf(d, one), o);
    }
    auto inf = m.find("_DataInfo_");
    if (inf != m.end() && inf->second.m == '{') {
        b.each(inf->second, b.head(inf->second.at), [&](const std::string & k, u64, Ref c) -> u64 {
            if (k == ":maxDims" && a->space.cls == 2) {
                JArrayP v = array(c, path, depth + 1);
                if (v && v->space.npoints() == size.size() && (v->type->cls == T_INT || v->type->cls == T_FLOAT)) {
                    const Bytes raw = all(*v);
                    std::vector<double> x(size.size());
                    Conv().run(*v->type, raw.data(), *nativeOf(mkfloat(8)), (u8*)x.data(), x.size());
                    for (size_t i = 0; i < x.size(); i++) {
                        a->space.maxdims[i] = x[i] > 9e15 ? UNDEF : std::max(size[i], x[i] > 0 ? (u64)x[i] : 0);
                    }
                }
            } else if (k == ":default" && isNum(c.m) && !cpx) {
                b.need(c.at, width(c.m));
                a->fill = converted(*markType(c.m), b.p + c.at, el->cls == T_ENUM ? *el->base : *el, 1);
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
    b.each(r, h, [&](const std::string & k, u64, Ref) -> u64 {
        note = note || k == "_ArrayType_";
        en = en || k == "_EnumValue_";
        return 0;
    });
    if (!note && !en) {
        return JArrayP();
    }
    Fields m = fields(r, path);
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

static void attributes(Doc& d, Ref info, const std::string& path, Node& n) {
    const std::string base = member(path, "_DataInfo_");
    i64 order = 0;
    d.b.each(info, d.b.head(info.at), [&](const std::string & k, u64, Ref c) -> u64 {
        if (k == "_DataReplaces_" || k.empty() || k[0] == ':') {
            return 0;
        }
        const std::string p = member(base, k);
        c = d.real(c, p);
        Attr a;
        a.name = k;
        a.cset = 1;
        if (JArrayP v = d.array(c, p)) {
            a.type = v->type;
            a.shape = v->space;
            a.shape.maxdims = a.shape.dims;
            a.data = d.all(*v);
        } else {                                    // a structure: its JSON text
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

Bytes jdHeap(File* f, u64 at, u32 n) {
    JFile& j = *f->jd;
    if (at & kHeap) {
        std::lock_guard<std::mutex> lk(j.mtx);
        const u64 k = at & ~kHeap;
        if (k >= j.heap.size()) {
            fail("text not found");
        }
        return j.heap[(size_t)k];
    }
    if (at > j.n || n > j.n - at) {
        fail("truncated BJData");
    }
    return Bytes(j.p + at, j.p + at + n);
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
