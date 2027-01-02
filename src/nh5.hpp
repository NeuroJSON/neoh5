/*
 * NeoH5 - an independent, compact implementation of the HDF5 file format
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 *
 * nh5.hpp: the internal data model. Nothing here crosses the C ABI.
 *
 * The model is deliberately small:
 *   Type    - an element type (number, string, record, list, ...)
 *   Shape   - an n-d extent plus a selection over it
 *   Node    - an object header in the file (group, dataset, named type)
 *   Store   - how a dataset's bytes are laid out (inline, flat, tiled)
 *   File    - byte I/O, allocation, superblock and global-heap bookkeeping
 */
#ifndef NEOH5_CORE_HPP
#define NEOH5_CORE_HPP

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <memory>
#include <stdexcept>
#include <functional>
#include <mutex>

/* limits that decide how data are stored; with the small ones, random tests take the paths of large arrays */
#ifdef NEOH5_SMALL_LIMITS
    #define LIMIT(normal, small) (small)
#else
    #define LIMIT(normal, small) (normal)
#endif

namespace nh5 {

struct GCol;
/* loops worth compiling for the processor's wider registers, chosen when the program starts */
#if defined(__x86_64__) && defined(__GLIBC__) && defined(__GNUC__) && !defined(__clang__) && !defined(__SANITIZE_ADDRESS__) \
    && !defined(__SANITIZE_THREAD__)
    #define NH5_WIDE __attribute__((optimize("tree-vectorize"), target_clones("avx2", "default")))
#else
    #define NH5_WIDE
#endif
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t i64;
typedef std::vector<u8> Bytes;

const u64 UNDEF = ~0ull;      // undefined address / unlimited extent

struct Error : std::runtime_error {
    explicit Error(const std::string& m) : std::runtime_error(m) {}
};
[[noreturn]] void fail(const char* fmt, ...);
/* a size or an index in memory: where size_t has 32 bits, one that does not fit is an error and not cut off */
template<class T> inline size_t memsz(T n) {
    if (sizeof(size_t) < 8 && (u64)n > ((size_t) - 1) / 2) {
        fail("%llu bytes or elements are more than a 32-bit program can hold", (unsigned long long)n);
    }
    return (size_t)n;
}

/* links and virtual datasets followed through nested calls: more are a loop */
struct LoopError : Error {
    LoopError() : Error("too many soft or external link hops, or nested virtual datasets") {}
};
struct Hops {
    static int& depth() {
        static thread_local int d = 0;
        return d;
    }
    Hops() {
        if (depth() >= 32) {
            throw LoopError();
        }
        depth()++;
    }
    ~Hops() {
        depth()--;
    }
};

/* ---------------------------------------------------------------- bytes */
u32 lookup3(const void* data, size_t len, u32 init = 0);   // Jenkins hashlittle
u32 fletcher32(const u8* data, size_t len);

inline u64 getle(const u8* p, int n) {
    u64 v = 0;
    for (int i = n - 1; i >= 0; i--) {
        v = (v << 8) | p[i];
    }
    return v;
}
inline void putle(u8* p, u64 v, int n) {
    for (int i = 0; i < n; i++, v >>= 8) {
        p[i] = (u8)v;
    }
}
inline int bytesfor(u64 v) {    // minimal bytes to hold v (>=1)
    int n = 1;
    while (n < 8 && (v >> (8 * n))) {
        n++;
    }
    return n;
}
inline int log2floor(u64 v) {
    int n = -1;
    while (v) {
        v >>= 1;
        n++;
    }
    return n;
}

/* bounds-checked little-endian reader over a byte range */
struct Rd {
    const u8* p, *b, *e;
    int so, sl;                  // size of offsets / lengths
    Rd(const u8* d, size_t n, int so_ = 8, int sl_ = 8) : p(d), b(d), e(d + n), so(so_), sl(sl_) {}
    void need(u64 n) const {
        if ((u64)(e - p) < n) {
            fail("truncated metadata");
        }
    }
    u64 u(int n) {
        need(n);
        u64 v = getle(p, n);
        p += n;
        return v;
    }
    u8 u1() {
        return (u8)u(1);
    }
    u16 u2() {
        return (u16)u(2);
    }
    u32 u4() {
        return (u32)u(4);
    }
    u64 u8_() {
        return u(8);
    }
    u64 addr() {
        u64 v = u(so);
        return (so < 8 && v == (UNDEF >> (64 - 8 * so))) ? UNDEF : v;
    }
    u64 len() {
        u64 v = u(sl);
        return (sl < 8 && v == (UNDEF >> (64 - 8 * sl))) ? UNDEF : v;
    }
    void skip(u64 n) {
        need(n);
        p += (size_t)n;
    }
    void sig(const char* s) {
        need(4);
        if (memcmp(p, s, 4)) {
            fail("bad signature, expected %s", s);
        }
        p += 4;
    }
    std::string cstr() {       // NUL-terminated
        const u8* q = p;
        while (q < e && *q) {
            q++;
        }
        if (q >= e) {
            fail("unterminated string");
        }
        std::string s((const char*)p, q - p);
        p = q + 1;
        return s;
    }
    std::string str(size_t n) {
        need(n);
        std::string s((const char*)p, n);
        p += n;
        return s;
    }
    size_t pos() const {
        return p - b;
    }
    size_t left() const {
        return e - p;
    }
    void align(size_t a) {
        size_t o = pos() % a;
        if (o) {
            skip(a - o);
        }
    }
};

/* little-endian writer */
struct Wr {
    Bytes b;
    int so, sl;
    explicit Wr(int so_ = 8, int sl_ = 8) : so(so_), sl(sl_) {
        b.reserve(120);
    }
    void u(u64 v, int n) {
        u8 t[8];
        putle(t, v, n);
        b.insert(b.end(), t, t + n);
    }
    void u1(u64 v) {
        u(v, 1);
    }
    void u2(u64 v) {
        u(v, 2);
    }
    void u4(u64 v) {
        u(v, 4);
    }
    void u8_(u64 v) {
        u(v, 8);
    }
    void addr(u64 v) {
        u(v, so);
    }
    void len(u64 v) {
        u(v, sl);
    }
    void raw(const void* p, size_t n) {
        b.insert(b.end(), (const u8*)p, (const u8*)p + n);
    }
    void raw(const std::string& s) {
        raw(s.data(), s.size());
    }
    void zeros(size_t n) {
        b.resize(b.size() + n, 0);
    }
    void pad(size_t a) {
        while (b.size() % a) {
            b.push_back(0);
        }
    }
    void sig(const char* s) {
        raw(s, 4);
    }
    size_t size() const {
        return b.size();
    }
    void cksum() {
        u4(lookup3(b.data(), b.size()));
    }
};

/* ---------------------------------------------------------------- types */
enum TClass { T_INT = 0, T_FLOAT = 1, T_TIME = 2, T_STRING = 3, T_BITS = 4, T_OPAQUE = 5,
              T_COMPOUND = 6, T_REF = 7, T_ENUM = 8, T_VLEN = 9, T_ARRAY = 10, T_COMPLEX = 11
            };

struct Type;
typedef std::shared_ptr<Type> TypeP;

struct Field {
    std::string name;
    size_t off;
    TypeP type;
};

/* One element type. Sizes are always the in-memory sizes; vlen elements are
 * pointers in memory (char* for strings, {size_t,void*} for sequences) and
 * 16-byte heap ids in the file - see fileLayout(). */
struct Type {
    TClass cls = T_INT;
    size_t size = 1;
    bool be = false;            // big-endian
    bool sign = true;           // int: signed
    u16 bitoff = 0, prec = 8;   // int/float/bitfield
    u8 epos = 0, esize = 0, mpos = 0, msize = 0, signpos = 0, norm = 2, pad = 0;
    u32 ebias = 0;
    u8 strpad = 0;              // string: 0 nullterm, 1 nullpad, 2 spacepad
    u8 cset = 0;                // 0 ascii, 1 utf8
    bool vstr = false;          // T_STRING of variable length (stored as T_VLEN kind 1 in file)
    u8 rtype = 0;               // ref: 0 object, 1 region
    std::string tag;            // opaque tag
    std::vector<Field> fields;  // compound members / enum names (off unused)
    std::vector<Bytes> evals;   // enum values (base size each)
    TypeP base;                 // enum/vlen/array/complex base
    std::vector<u64> adims;     // array dims
    bool locked = false;        // predefined: immutable
    u64 named = UNDEF;          // address of committed (named) type object, if any
    void* nfile = nullptr;      // File* owning the committed type

    bool isvlen() const {
        return cls == T_VLEN || (cls == T_STRING && vstr);
    }
    bool hasvlen() const;       // contains vlen anywhere
    std::string desc() const;   // debug description
};

TypeP mkint(int bytes, bool sign, bool be = false);
TypeP mkfloat(int bytes, bool be = false);
TypeP mklongdouble();                                // this platform's long double
TypeP mkcomplex(const TypeP& part);                  // two floating-point numbers
TypeP mkstr(size_t n, bool vlen, u8 pad = 0, u8 cset = 0);
TypeP clone(const TypeP& t);
bool same(const Type& a, const Type& b);            // structural equality
TypeP fileLayout(const TypeP& t);                   // memory -> file layout (vlen 16B)
TypeP memLayout(const TypeP& t);                    // file -> memory layout
TypeP nativeOf(const TypeP& t);                     // native-endian equivalent

struct File;
TypeP decodeType(Rd& r, File* f);
void encodeType(Wr& w, const Type& t);              // t must be file layout
TypeP decodeTypeMsg(const Bytes& raw, u8 msgflags, File* f);

/* element conversion between two types; fsrc/fdst tell which side is in the
 * file encoding (vlen as heap ids). n elements, strides = type sizes. */
struct Conv {
    File* f = nullptr;
    bool srcfile = false, dstfile = false;
    void run(const Type& st, const u8* s, const Type& dt, u8* d, size_t n);
};
bool convertible(const Type& a, const Type& b);
void reclaim(const Type& t, u8* buf, size_t n);     // free vlen memory

/* ---------------------------------------------------------------- shapes */
enum { SEL_NONE = 0, SEL_ALL = 1, SEL_HYPER = 2, SEL_POINTS = 3, SEL_RUNS = 4 };   // the last: internal
enum { OP_SET = 0, OP_OR = 1, OP_AND = 2, OP_XOR = 3, OP_NOTB = 4, OP_NOTA = 5,
       OP_APPEND = 6, OP_PREPEND = 7
     };

struct Slab {
    int op;
    std::vector<u64> start, stride, count, block;
};

struct Shape {
    int cls = 2;                 // 0 null, 1 scalar, 2 simple
    std::vector<u64> dims, maxdims;
    int sel = SEL_ALL;
    std::vector<Slab> slabs;
    std::vector<u64> pts;        // npts*rank
    std::vector<u64> lens;       // SEL_RUNS: elements along the last dim from each point
    std::vector<i64> offset;     // H5Soffset_simple
    int rank() const {
        return (int)dims.size();
    }
    u64 npoints() const;         // extent size
    u64 nselected() const;
    void selectAll() {
        sel = SEL_ALL;
        slabs.clear();
        pts.clear();
    }
    void selectNone() {
        sel = SEL_NONE;
        slabs.clear();
        pts.clear();
    }
    /* iterate selected elements as row runs, in HDF5 selection order:
     * cb(coord[rank], len) where the run extends along the last dim */
    void rows(const std::function<void(const u64*, u64)>& cb) const;
    /* single box (start,count) if the selection is one dense box */
    bool box(std::vector<u64>& start, std::vector<u64>& count) const;
    bool bounds(std::vector<u64>& lo, std::vector<u64>& hi) const;
};
Bytes encodeShape(const Shape& s, int sl = 8);
Shape decodeShape(const Bytes& raw, int sl = 8);
std::vector<u64> hyperBlocks(const Shape& s);             // first and last corner of each block
Shape simplified(const Shape& s);                         // a combined hyperslab selection in its plainest form
bool sameShape(const Shape& a, const Shape& b);
Bytes encodeSel(const Shape& s, bool regular = false);    // regular: a hyperslab as start, stride, count, block
void decodeSel(Rd& r, Shape& s, bool anyrank = false);    // anyrank: the rank comes from the selection

/* ---------------------------------------------------------------- nodes */
enum { M_NIL = 0, M_SPACE = 1, M_LINFO = 2, M_DTYPE = 3, M_FILLOLD = 4, M_FILL = 5,
       M_LINK = 6, M_EFL = 7, M_LAYOUT = 8, M_BOGUS = 9, M_GINFO = 10, M_FILTER = 11,
       M_ATTR = 12, M_COMMENT = 13, M_MTIMEOLD = 14, M_SHMTAB = 15, M_CONT = 16,
       M_STAB = 17, M_MTIME = 18, M_BTREEK = 19, M_DRVINFO = 20, M_AINFO = 21,
       M_REFCNT = 22, M_FSINFO = 23
     };

struct Msg {
    u16 type;
    u8 flags;
    u16 corder = 0;
    Bytes data;
};

enum NodeKind { N_UNKNOWN = 0, N_GROUP = 1, N_DATASET = 2, N_TYPE = 3 };


struct Attr {
    std::string name;
    TypeP type;                 // file layout
    Shape shape;
    Bytes data;                 // file encoding
    u8 cset = 0;
    i64 corder = -1;
};

struct Link {
    std::string name;
    int kind = 0;               // 0 hard, 1 soft, 64 external
    u64 addr = UNDEF;
    std::string target, extfile;   // soft target / external (file, path)
    i64 corder = -1;
    u8 cset = 0;
};

struct JFile;                   // a JData document, an array in one, and one being written: jdata.hpp
struct JArray;
struct JWriter;

struct Node {
    File* f;
    u64 addr;
    int ver = 2;
    u8 oflags = 0x02;            // v2 header flags
    u32 nref = 1;
    u32 times[4] = {0, 0, 0, 0};
    std::vector<Msg> msgs;
    std::vector<std::pair<u64, u64> > blocks;   // (addr, size) of each header chunk
    bool dirty = false;
    bool fresh = false;                         // created but not linked yet
    bool lcached = false;                       // link listing cache
    std::vector<Link> lcache;
    std::shared_ptr<JArray> jd;                 // a dataset of a JData document
    std::unordered_map<std::string, size_t> aidx;   // attribute -> its place in msgs, when there are many
    bool aok = false;                           // aidx is complete
    std::map<std::string, std::pair<u64, u64> > spilled;   // attribute -> its (addr, size) in dense storage
    explicit Node(File* f_, u64 a) : f(f_), addr(a) {}
    Msg* find(u16 type, int nth = 0);
    void add(u16 type, const Bytes& d, u8 fl = 0);
    void drop(u16 type);
    NodeKind kind();
    u32 refs();                                 // link count
    void setRefs(u32 n);
};
typedef std::shared_ptr<Node> NodeP;

/* generic on-disk structures shared by groups and chunk indices */
void bt2Iterate(File* f, u64 hdr, const std::function<void(const u8*, size_t)>& cb);
/* what a shared header message stands for: one in the shared message heap or in another object */
Bytes sharedMsg(File* f, u16 type, const Bytes& raw);
Bytes sharedGet(File* f, u16 type, const u8* id, size_t idlen);
Bytes fheapGet(File* f, u64 hdr, const u8* id, size_t idlen);
Bytes encodeLink(const Link& l);
Link decodeLink(const Bytes& raw, File* f);

/* group access */
std::vector<Link> listLinks(Node& g);                     // name order
bool findLink(Node& g, const std::string& name, Link& out);
void addLink(Node& g, const Link& l);
bool delLink(Node& g, const std::string& name);
std::vector<Link> storedLinks(Node& g);                   // as they are stored: in the order of creation, if that is known
void setLinks(Node& g, const std::vector<Link>& v);       // all links of a new group that tracks their order
void makeGroup(Node& n, int order = 0);                   // init a new-style group; order: of links, 1 tracked, 2 indexed

/* attributes */
Bytes encodeAinfo(int order = 0, u64 next = 0);           // the message that describes an object's attributes
void orderAttrs(Node& o, int order);                      // set how a new object tracks their creation order
std::vector<Attr> listAttrs(Node& o);
bool findAttr(Node& o, const std::string& name, Attr& out);
void putAttr(Node& o, const Attr& a);                     // add or replace
void countType(File* f, const TypeP& t, int change);     // a use of a named type, or one less
bool delAttr(Node& o, const std::string& name);
bool attrsTooLarge(const Node& o);                        // an attribute does not fit a header message
std::vector<Msg> denseAttrMsgs(Node& o);                  // write dense storage, return the header's messages
Attr decodeAttr(const Bytes& raw, File* f);
Bytes encodeAttr(const Attr& a);

/* ---------------------------------------------------------------- storage */
struct Filter {
    u16 id;
    u16 flags;                  // bit0 optional
    std::string name;
    std::vector<u32> cd;
};

struct Chunk {
    u64 addr = UNDEF, size = 0;
    u32 mask = 0;               // (of a JData document: see jdPack)
    std::vector<u64> ext;       // of a JData document: the elements stored, when fewer than a full chunk
};

/* a chunk as the filters have not seen it, kept in memory (dataset.cpp) */
struct Cached {
    Bytes data;
    bool dirty = false;         // newer than the file
    u64 used = 0;               // when, for choosing what to drop
    u64 put = 0;                // elements written since it was stored
    bool full = false;          // as many as it has: most likely it is finished
};

struct Store {
    u32 vidx = 0;               // virtual: the mappings' index in the heap collection at addr
    int cls = 1;                // 0 compact, 1 contiguous, 2 chunked, 3 virtual
    int ver = 3;
    u64 addr = UNDEF, size = 0;
    Bytes inl;                  // compact data
    std::vector<u64> cdims;     // chunk dims (rank)
    u32 esize = 0;
    int idx = 0;                // 0 btree-v1, 1 single, 2 implicit, 3 farray, 4 earray, 5 btree-v2
    u8 lflags = 0;              // v4 layout flags
    u64 sfsize = 0;
    u32 smask = 0;              // single chunk filtered size/mask
    u8 iparam[6] = {0, 0, 0, 0, 0, 0};
    u32 bt2node = 0;
};

/* one mapping of a virtual dataset: the elements that src selects in a source dataset are those
 * that dst selects in the virtual one, in order */
struct VMap {
    std::string file, dset;     // "." is the virtual dataset's own file
    Shape src, dst;
    u64 slices = UNDEF;         // of an unlimited selection: those that exist, along ...
    int sdim = -1, ddim = -1;   // ... these dimensions
};
struct VSource;                 // an open source dataset

struct Dataset {
    NodeP node;
    TypeP ftype;                // file layout
    Shape space;
    Store st;
    std::vector<Filter> filters;
    Bytes fill;                 // file encoding, empty = zeros
    int alloct = 2, fillt = 2;  // allocation / fill write time
    bool fillset = false, fillundef = false;
    std::string extfile;        // unsupported marker
    /* chunk table keyed by scaled coords */
    bool loaded = false, idirty = false;
    std::map<std::vector<u64>, Chunk> chunks;
    std::map<std::vector<u64>, std::shared_ptr<Cached> > cache;   // some of the chunks, decoded
    std::vector<u64> treenodes;         // the chunk index's blocks in the file, to be written again
    std::mutex mtx;                     // of the cache
    /* virtual datasets (virtual.cpp) */
    std::vector<VMap> vmaps, vuse;      // as stored, and with unlimited ones resolved
    int vview = 1;                      // 0: up to the first missing source, 1: to the last available
    u64 vgap = 0;                       // missing sources to skip when looking for further ones
    std::string vprefix;                // directories to look for sources in
    std::map<std::string, std::shared_ptr<VSource> > vopen;
    explicit Dataset(const NodeP& n);
    void load();                // parse messages
    void loadChunks();
    void readIndex();
    std::shared_ptr<Cached> cached(const std::vector<u64>& sc);   // null: not in memory
    void keep(const std::vector<u64>& sc, const std::shared_ptr<Cached>& c);
    void storeChunks(std::vector<std::pair<std::vector<u64>, std::shared_ptr<Cached> > >& v);
    void storeChunk(const std::vector<u64>& sc, Bytes& raw, std::mutex& m);
    void syncChunks();          // changed chunks go to the file
    void dropChunk(const std::vector<u64>& sc);
    void read(const Type& mt, const Shape& fsel, const Shape& msel, void* buf);
    void write(const Type& mt, const Shape& fsel, const Shape& msel, const void* buf);
    void extend(const std::vector<u64>& nd);
    void fillOutside(const std::vector<u64>& nd);
    void flush();               // write back chunk index / messages
    u64 storageSize();
    u64 chunkBytes() const;
    void loadVirtual();
    void refreshVirtual();      // the extent, which can follow that of the sources
    std::shared_ptr<VSource> source(const VMap& m);            // null: missing
    void virtualIO(const Type& mt, const Shape& fsel, const Shape& msel, u8* buf, bool wr);
    u32 chunkMask(const std::vector<u64>& sc, const Chunk& c) const;   // the filters a chunk did not go through
    void filterEdges();         // give up storing partial edge chunks unfiltered, before a change
};
typedef std::shared_ptr<Dataset> DatasetP;

struct DCreate {               // dataset creation options
    int layout = -1;            // -1 auto, 0 compact, 1 contiguous, 2 chunked, 3 virtual
    std::vector<u64> chunk;
    std::vector<Filter> filters;
    Bytes fill;                 // memory-type fill (converted on create)
    bool nofill = false;        // the value of elements never written is undefined
    TypeP filltype;
    int alloct = 0, fillt = 2;
    bool track_times = false;
    int attrorder = 0;          // attributes' creation order: 1 tracked, 2 indexed
    std::vector<VMap> vmaps;    // the mappings of a virtual dataset (layout 3)
    bool rawfilters = false;    // the filters' parameters are complete (a copy of a dataset)
};
Bytes encodeVirtual(File* f, const std::vector<VMap>& v, const Shape& sp);
DatasetP datasetOf(File* f, const NodeP& n);              // opened once per file
void describe(Dataset& d);                                // its header messages, from the fields above
DatasetP createDataset(File* f, const TypeP& mtype, const Shape& sp, const DCreate& opt, NodeP& out);

/* filters */
typedef size_t (*FilterFn)(unsigned flags, size_t ncd, const unsigned* cd, size_t nbytes, size_t* bufsize, void** buf);
struct FilterDef {
    u16 id;
    std::string name;
    FilterFn fn;
};
enum { F_NBIT = 5, F_SCALEOFFSET = 6, F_LZF = 32000 };
bool builtinFilter(u16 id);                               // one of these three (filters.cpp)
void filterParams(Filter& f, const Type& t, u64 nelem, const Bytes& fill);   // set those that depend on the dataset
void decodeBuiltin(const Filter& f, Bytes& buf, size_t expect);
bool encodeBuiltin(const Filter& f, Bytes& buf);          // false: did not shrink
void registerFilter(u16 id, const char* name, FilterFn fn);
bool filterAvail(u16 id);
void unfilter(const std::vector<Filter>& fl, u32 mask, Bytes& buf, size_t expect);
void applyFilters(const std::vector<Filter>& fl, Bytes& buf, u32& mask, size_t esize);
extern int g_nthreads;          // worker threads for chunk I/O (0 = auto)
int nthreads();                 // that many, or as many as the machine has
/* fn(0) ... fn(n-1) on up to nth threads; few jobs leave each of them several threads of its own */
void pfor(size_t n, int nth, const std::function<void(size_t)>& fn);
extern u64 g_cachebytes;        // decoded chunks in memory, for each file

/* ---------------------------------------------------------------- file */
struct File : std::enable_shared_from_this<File> {
    int fd = -1;
    bool rw = false;
    std::string path;
    const u8* map = nullptr;
    size_t mapsz = 0;
    std::vector<std::pair<const u8*, size_t> > oldmaps;   // earlier maps (views into them stay valid until close)
    u64 base = 0;               // absolute address of superblock base
    u64 sbpos = 0;              // absolute superblock position
    int sbver = 2, so = 8, sl = 8;
    u64 eof = 0;                // relative end of allocated space
    u64 root = UNDEF;
    u64 sbext = UNDEF;
    int gleafK = 4, gnodeK = 16, chunkK = 32;
    u32 sbflags = 0;
    Bytes sbraw;                // raw v0/v1 superblock for rewrite
    bool sbdirty = false;
    u64 eofSaved = UNDEF;         // end-of-file last written to the superblock
    u64 userblock = 0;
    std::vector<Bytes> bufs;      // memory of chunks that were dropped, to be used again
    u64 fullsz = 0, fulls = 0;    // the finished ones among them, and their number
    u64 cachesz = 0, tick = 0;    // bytes of decoded chunks in memory, and a clock for their use
    std::mutex cmtx;              // of these two
    /* small writes past what the file holds are put together in memory first (File::write) */
    Bytes tail;
    u64 tailat = UNDEF;           // absolute position of tail[0]; UNDEF: no write yet
    std::mutex tmtx;
    bool unnamed = false;         // from beside(), and has not replaced a file yet
    bool shrunk = false;          // the last place was given up: the file gets shorter
    std::multimap<u64, u64> spare;   // places given up since the file was opened: size -> address
    std::shared_ptr<JFile> jd;    // a JData document, not an HDF5 file
    std::shared_ptr<JWriter> jw;  // a JData document that can be changed, or is new (then jd is null)
    std::vector<std::pair<u32, u64> > shared;             // shared message table: (message types, heap)

    std::map<u64, NodeP> nodes;              // open/parsed object headers
    std::map<u64, std::shared_ptr<Dataset> > dsets;   // opened datasets (owns chunk indices)
    std::map<u64, std::shared_ptr<struct GCol> > gheap;   // cached global heap collections
    std::mutex gmtx;
    /* global heap writer */
    u64 gcol = UNDEF;
    Bytes gbuf;
    u16 gnext = 1;
    size_t gused = 0;

    ~File();
    static std::shared_ptr<File> open(const std::string& p, bool rw);
    static std::shared_ptr<File> create(const std::string& p, bool excl, u64 userblock = 0);
    void read(u64 a, void* buf, u64 size);
    const u8* view(u64 a, u64 size, Bytes& tmp);
    void cover(u64 a, u64 n);   // map again when [a, a + n) lies past the map (single-threaded)
    void write(u64 a, const void* buf, size_t n, bool meta = false);      // meta: not an array's data
    u8* mapOut(u64 a, u64 n);   // memory to write a large range through, or null
    void unmapOut(u8* p, u64 a, u64 n);
    u64 alloc(u64 n, u64 align = 8);
    void release(u64 a, u64 n);     // a place that nothing refers to any more
    void trimCache();               // drop decoded chunks when there are too many
    Rd rd(const u8* p, size_t n) {
        return Rd(p, n, so, sl);
    }
    Wr wr() {
        return Wr(so, sl);
    }
    NodeP node(u64 addr);                    // parse (cached)
    NodeP newNode(size_t reserve);           // allocate a fresh v2 header
    void saveNode(Node& n);                  // serialize header
    void flush(bool closing = false);
    void close();
    void fitSize();             // the file ends where the allocated space does
    /* a new file that replaces this one (JData documents) */
    std::shared_ptr<File> beside();     // open for writing, in the same folder; null: not possible
    void takeName(File& o);     // o gets this file's name
    void adopt(File& o);        // go on with the file that o has open, and give up this one's
    void put(u64 a, const void* buf, size_t n);      // at once, whatever lies there
    /* global heap */
    Bytes gget(u64 col, u32 idx);
    /* the same without a copy, for many objects: p is valid as long as hold, or own, is */
    struct HeapRef {
        u64 col = UNDEF;
        std::shared_ptr<GCol> hold;
        Bytes own;
        const u8* p = nullptr;
        size_t n = 0;
    };
    void gref(u64 col, u32 idx, HeapRef& r);
    void gput(const u8* data, size_t n, u64& col, u32& idx);
    void gflush();
    void writeSuper();
    u64 fileSize();             // with what is still in tail
    u64 diskSize();
    void flushTail();           // the caller holds tmtx, or is the only thread
};
typedef std::shared_ptr<File> FileP;

bool isHDF5(const std::string& p);
bool canOpen(const std::string& p);                       // HDF5, or a JData document
FileP openFile(const std::string& path, bool rw);         // or the one already open
/* a file named in f, looked for in the directories of prefix, then that of f; null: not found */
FileP findLinked(File* f, const std::string& name, const std::string& prefix);

/* path walk: resolve a '/'-separated path from a node. An external link leads into another file:
 * the result's f says which, and the result keeps that file open */
NodeP walk(File* f, NodeP from, const std::string& path, bool follow = true, Link* last = nullptr);

} // namespace nh5
#endif
