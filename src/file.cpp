/*
 * NeoH5 - file layer: byte I/O, superblock, object headers, global heap
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "nh5.hpp"
#include "jdata.hpp"
#include <cstdarg>
#include <cstdio>
#include <algorithm>
#include <cerrno>
#include <climits>
#include <fcntl.h>
#include <sys/stat.h>
/* Windows has no mmap, and Emscripten's copies the file: a later write would not be seen through it */
#ifndef NEOH5_NO_MAPS
    #if defined(_WIN32) || defined(__EMSCRIPTEN__)
        #define NEOH5_NO_MAPS 1
    #else
        #define NEOH5_NO_MAPS 0
    #endif
#endif

#ifdef _WIN32
    #include <io.h>
    #include <windows.h>
#else
    #include <unistd.h>
    #include <sys/mman.h>
#endif
#ifdef __linux__
    #include <sys/vfs.h>
#endif

namespace nh5 {

static const u8 SIG[8] = {0x89, 'H', 'D', 'F', '\r', '\n', 0x1a, '\n'};

void fail(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    throw Error(buf);
}

/* ---------------------------------------------------------------- checksums */
#define ROT(x,k) (((x)<<(k)) | ((x)>>(32-(k))))
u32 lookup3(const void* data, size_t length, u32 initval) {
    const u8* k = (const u8*)data;
    u32 a, b, c;
    a = b = c = 0xdeadbeef + ((u32)length) + initval;
    while (length > 12) {
        a += k[0] + ((u32)k[1] << 8) + ((u32)k[2] << 16) + ((u32)k[3] << 24);
        b += k[4] + ((u32)k[5] << 8) + ((u32)k[6] << 16) + ((u32)k[7] << 24);
        c += k[8] + ((u32)k[9] << 8) + ((u32)k[10] << 16) + ((u32)k[11] << 24);
        a -= c;
        a ^= ROT(c, 4);
        c += b;
        b -= a;
        b ^= ROT(a, 6);
        a += c;
        c -= b;
        c ^= ROT(b, 8);
        b += a;
        a -= c;
        a ^= ROT(c, 16);
        c += b;
        b -= a;
        b ^= ROT(a, 19);
        a += c;
        c -= b;
        c ^= ROT(b, 4);
        b += a;
        length -= 12;
        k += 12;
    }
    switch (length) {
        case 12:
            c += ((u32)k[11]) << 24; /* fallthrough */
        case 11:
            c += ((u32)k[10]) << 16; /* fallthrough */
        case 10:
            c += ((u32)k[9]) << 8; /* fallthrough */
        case 9:
            c += k[8]; /* fallthrough */
        case 8:
            b += ((u32)k[7]) << 24; /* fallthrough */
        case 7:
            b += ((u32)k[6]) << 16; /* fallthrough */
        case 6:
            b += ((u32)k[5]) << 8; /* fallthrough */
        case 5:
            b += k[4]; /* fallthrough */
        case 4:
            a += ((u32)k[3]) << 24; /* fallthrough */
        case 3:
            a += ((u32)k[2]) << 16; /* fallthrough */
        case 2:
            a += ((u32)k[1]) << 8; /* fallthrough */
        case 1:
            a += k[0];
            break;
        case 0:
            return c;
    }
    c ^= b;
    c -= ROT(b, 14);
    a ^= c;
    a -= ROT(c, 11);
    b ^= a;
    b -= ROT(a, 25);
    c ^= b;
    c -= ROT(b, 16);
    a ^= c;
    a -= ROT(c, 4);
    b ^= a;
    b -= ROT(a, 14);
    c ^= b;
    c -= ROT(b, 24);
    return c;
}

/* sums of 128 big-endian words, and of each word times the number of words from it to the end */
NH5_WIDE static void fletcherBlock(const u8* p, u32& sum, u32& weighted) {
    u16 w[128];
    memcpy(w, p, sizeof w);
    const u16 probe = 1;
    const bool big = !*(const u8*)&probe;
    u32 a = 0, b = 0;
    for (u32 k = 0; k < 128; k++) {
        const u32 v = big ? w[k] : (u16)(w[k] << 8 | w[k] >> 8);
        a += v;
        b += v * (128 - k);
    }
    sum = a;
    weighted = b;
}

u32 fletcher32(const u8* data, size_t len) {
    // Both sums are kept modulo 65535. Folding carries, as the definition does, never turns a sum that is
    // not zero into zero: a multiple of 65535 is 65535 then.
    u64 s1 = 0, s2 = 0;
    bool any = false;
    size_t n = len / 2;
    for (; n >= 128; n -= 128, data += 256) {
        u32 a, b;
        fletcherBlock(data, a, b);
        s2 = (s2 + 128 * s1 + b) % 65535;
        s1 = (s1 + a) % 65535;
        any |= a != 0;
    }
    for (; n; n--, data += 2) {
        const u32 v = (u32)data[0] << 8 | data[1];
        s1 += v;
        s2 += s1;
        any |= v != 0;
    }
    if (len % 2) {
        s1 += (u32) * data << 8;
        s2 += s1;
        any |= *data != 0;
    }
    s1 %= 65535;
    s2 %= 65535;
    if (any) {
        s1 = s1 ? s1 : 65535;
        s2 = s2 ? s2 : 65535;
    }
    return (u32)(s2 << 16 | s1);
}

/* ---------------------------------------------------------------- raw I/O */
static void preadAll(int fd, void* buf, size_t n, u64 off) {
    u8* p = (u8*)buf;
    while (n) {
#ifdef _WIN32
        HANDLE h = (HANDLE)_get_osfhandle(fd);
        OVERLAPPED ov;
        memset(&ov, 0, sizeof(ov));
        ov.Offset = (DWORD)off;
        ov.OffsetHigh = (DWORD)(off >> 32);
        DWORD got = 0, ask = n > 0x40000000 ? 0x40000000 : (DWORD)n;
        if (!ReadFile(h, p, ask, &got, &ov) || got == 0) {
            fail("read error at %llu", (unsigned long long)off);
        }
        long long r = got;
#else
        ssize_t r = ::pread(fd, p, n, (off_t)off);
        if (r <= 0) {
            fail("read beyond end of file at %llu", (unsigned long long)off);
        }
#endif
        p += r;
        n -= r;
        off += r;
    }
}
static void pwriteAll(int fd, const void* buf, size_t n, u64 off) {
    const u8* p = (const u8*)buf;
    while (n) {
#ifdef _WIN32
        HANDLE h = (HANDLE)_get_osfhandle(fd);
        OVERLAPPED ov;
        memset(&ov, 0, sizeof(ov));
        ov.Offset = (DWORD)off;
        ov.OffsetHigh = (DWORD)(off >> 32);
        DWORD put = 0, ask = n > 0x40000000 ? 0x40000000 : (DWORD)n;
        if (!WriteFile(h, p, ask, &put, &ov) || put == 0) {
            fail("write error");
        }
        long long r = put;
#else
        ssize_t r = ::pwrite(fd, p, n, (off_t)off);
        if (r <= 0) {
            fail("write error at %llu", (unsigned long long)off);
        }
#endif
        p += r;
        n -= r;
        off += r;
    }
}

u64 File::fileSize() {
    const u64 n = diskSize();
    return tail.empty() ? n : std::max(n, tailat + tail.size());
}
u64 File::diskSize() {
#ifdef _WIN32
    struct _stati64 st;
    if (_fstati64(fd, &st)) {
        return 0;
    }
#else
    struct stat st;
    if (fstat(fd, &st)) {
        return 0;
    }
#endif
    return (u64)st.st_size;
}

void File::read(u64 a, void* buf, u64 size) {
    const size_t n = memsz(size);
    if (n == 0) {
        return;                     // nothing to read (buf may be null)
    }
    if (jw) {
        if (const u8* p = jdMem(this, a, n)) {
            memcpy(buf, p, n);
            return;
        }
    }
    u64 abs = base + a;
    if (map && n <= mapsz && abs <= mapsz - n) {   /* (no wrap-around for corrupt sizes) */
        memcpy(buf, map + abs, n);
        return;
    }
    if (rw) {
        std::lock_guard<std::mutex> lk(tmtx);
        if (!tail.empty() && abs + n > tailat) {
            if (abs >= tailat && n <= tail.size() && abs - tailat <= tail.size() - n) {
                memcpy(buf, &tail[memsz(abs - tailat)], n);
                return;
            }
            flushTail();
        }
    }
    preadAll(fd, buf, n, abs);
}
void File::cover(u64 a, u64 n) {
#if !NEOH5_NO_MAPS
    // a large range past the map (a file that grew since it was opened, as one being written):
    // map the file again, so reads copy from the page cache without a read call; the old map is
    // kept until close, as views into it may still be in use. Not thread-safe: call it before
    // reading from several threads.
    u64 abs = base + a;
    if ((map && n <= mapsz && abs <= mapsz - n) || (jw && jdMem(this, a, n))) {
        return;
    }
    flushTail();
    u64 sz = diskSize();
    if (abs > sz || n > sz - abs) {
        return;
    }
    void* m = mmap(nullptr, sz, PROT_READ, MAP_SHARED, fd, 0);
    if (m != MAP_FAILED) {
        if (map) {
            oldmaps.emplace_back(map, mapsz);
        }
        map = (const u8*)m;
        mapsz = sz;
    }
#else
    (void)a;
    (void)n;
#endif
}
const u8* File::view(u64 a, u64 size, Bytes& tmp) {
    const size_t n = memsz(size);
    if (a == UNDEF) {
        fail("access to undefined address");
    }
    if (jw) {
        if (const u8* p = jdMem(this, a, n)) {
            return p;
        }
    }
    u64 abs = base + a;
    if (map && n <= mapsz && abs <= mapsz - n) {   /* (no wrap-around for corrupt sizes) */
        return map + abs;
    }
    if (n > fileSize() || abs > fileSize() - n) {
        fail("read beyond the end of the file");   /* a corrupt size or address */
    }
    tmp.resize(n);
    read(a, tmp.data(), n);
    return tmp.data();
}
void File::write(u64 a, const void* buf, size_t n, bool meta) {
    if (!rw) {
        fail("file is read-only");
    }
    if (!n) {
        return;
    }
    if (jw) {
        if (u8* p = jdMem(this, a, n, true)) {
            memcpy(p, buf, n);
            return;
        }
    }
    const u64 abs = base + a;
    {
        // A file is full of small pieces, and each write call costs as much as copying some kilobytes:
        // those past the end of the file go to memory, up to a limit, and then to the file as one.
        const size_t limit = 32u << 20, small = meta ? limit / 2 : 64u << 10;
        std::lock_guard<std::mutex> lk(tmtx);
        if (tailat == UNDEF) {
            tailat = diskSize();
        }
        if (n <= small && abs >= tailat) {
            const u64 gap = abs - tailat;
            if (gap > tail.size() + small || gap + n > limit) {
                flushTail();
                tailat = abs;
            }
            const size_t at = memsz(abs - tailat);
            if (tail.size() < at + n) {
                tail.resize(at + n);
            }
            memcpy(&tail[at], buf, n);
            return;
        }
        if (abs + n > tailat) {
            flushTail();                // this write may lie over it
            tailat = std::max(tailat, abs + n);
        }
    }
    pwriteAll(fd, buf, n, abs);
}
void File::flushTail() {
    if (!tail.empty()) {
        pwriteAll(fd, tail.data(), tail.size(), tailat);
        tailat += tail.size();
        tail.clear();
    }
}
/* Writing through a map lets several threads copy at once, which write calls to one file do not.
 * Space must be certain first: a full disk is an error for a write call, but a signal for a map. */
u8* File::mapOut(u64 a, u64 n) {
    if (jw) {
        if (u8* p = jdMem(this, a, n, true)) {
            return p;
        }
    }
#ifdef __linux__
    const u64 abs = base + a, page = (u64)sysconf(_SC_PAGESIZE), lo = abs / page * page;
    struct statfs fs;
    {
        std::lock_guard<std::mutex> lk(tmtx);
        flushTail();
        tailat = std::max(tailat == UNDEF ? diskSize() : tailat, abs + n);
    }
    if (!rw || fstatfs(fd, &fs)) {
        return nullptr;
    }
    if (fs.f_type == 0x01021994) {          // in memory: reserving would clear all pages first
        if ((u64)fs.f_bavail * (u64)fs.f_bsize < 2 * n + (256u << 20)) {
            return nullptr;
        }
        if (diskSize() < abs + n && ftruncate(fd, (off_t)(abs + n))) {
            return nullptr;
        }
    } else if (fallocate(fd, 0, (off_t)abs, (off_t)n)) {
        return nullptr;
    }
    void* m = mmap(nullptr, memsz(abs + n - lo), PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)lo);
    return m == MAP_FAILED ? nullptr : (u8*)m + (abs - lo);
#else
    (void)a;
    (void)n;
    return nullptr;
#endif
}
void File::unmapOut(u8* p, u64 a, u64 n) {
    if (jw && jdMem(this, a, n)) {
        return;
    }
#ifdef __linux__
    const u64 page = (u64)sysconf(_SC_PAGESIZE), head = (base + a) % page;
    munmap(p - head, memsz(n + head));
#else
    (void)p;
    (void)a;
    (void)n;
#endif
}
void File::release(u64 a, u64 n) {
    if (jw) {
        jdFree(this, a);
        return;
    }
    if (a + n == eof) {
        eof = a;                    // the last place in the file
        shrunk = true;
        return;
    }
    if (n >= 64 && a % 8 == 0) {
        spare.insert(std::make_pair(n, a));
    }
}
u64 File::alloc(u64 n, u64 align) {
    if (jw) {
        return jdAlloc(this, n);
    }
    if (align == 8 && !spare.empty() && n >= 64) {
        // a place that is not much too large
        auto it = spare.lower_bound(n);
        if (it != spare.end() && it->first - n <= n / 4) {
            const u64 a = it->second, left = it->first - n, cut = (n + 7) / 8 * 8;
            spare.erase(it);
            if (left >= 64 + 7) {
                spare.insert(std::make_pair(left - (cut - n), a + cut));
            }
            return a;
        }
    }
    u64 a = (eof + align - 1) / align * align;
    eof = a + n;
    return a;
}

/* ---------------------------------------------------------------- superblock */
bool isHDF5(const std::string& p) {
    FILE* fp = fopen(p.c_str(), "rb");
    if (!fp) {
        return false;
    }
    u8 b[8];
    bool ok = false;
    for (u64 pos = 0; !ok; pos = pos ? pos * 2 : 512) {
        if (fseek(fp, (long)pos, SEEK_SET) || fread(b, 1, 8, fp) != 8) {
            break;
        }
        ok = !memcmp(b, SIG, 8);
        if (pos > (1ull << 40)) {
            break;
        }
    }
    fclose(fp);
    return ok;
}
bool canOpen(const std::string& p) {
    return isHDF5(p) || isJData(p);
}

File::~File() {
    try {
        close();
    } catch (...) {}
}

static void mapFile(File* f) {
#if NEOH5_NO_MAPS
    (void)f;
#else
    u64 sz = f->fileSize();
    if (sz) {
        void* m = mmap(nullptr, sz, PROT_READ, MAP_SHARED, f->fd, 0);
        if (m != MAP_FAILED) {
            f->map = (const u8*)m;
            f->mapsz = sz;
        }
    }
#endif
}
/* offsets and lengths are 2, 4 or 8 bytes (a corrupt superblock says otherwise) */
static void checkSizes(int so, int sl) {
    if ((so != 2 && so != 4 && so != 8) || (sl != 2 && sl != 4 && sl != 8)) {
        fail("superblock has invalid offset or length sizes");
    }
}

FileP File::open(const std::string& p, bool rw) {
    FileP f(new File());
    f->path = p;
    f->rw = rw;
#ifdef _WIN32
    f->fd = ::_open(p.c_str(), (rw ? _O_RDWR : _O_RDONLY) | _O_BINARY);
#else
    f->fd = ::open(p.c_str(), rw ? O_RDWR : O_RDONLY);
#endif
    if (f->fd < 0) {
        fail("cannot open file '%s'", p.c_str());
    }
    mapFile(f.get());
    if (!isHDF5(p) && jdOpen(f.get())) {
        if (rw) {
            jdEdit(f.get());
        }
        return f;
    }
    u64 fsz = f->fileSize();
    u8 b[8];
    u64 pos = 0;
    for (;;) {
        if (pos + 8 > fsz) {
            fail("'%s' is not an HDF5 file", p.c_str());
        }
        preadAll(f->fd, b, 8, pos);
        if (!memcmp(b, SIG, 8)) {
            break;
        }
        pos = pos ? pos * 2 : 512;
    }
    f->sbpos = pos;
    f->base = pos;
    f->userblock = pos;
    u8 hd[4];
    preadAll(f->fd, hd, 4, pos + 8);
    f->sbver = hd[0];
    if (f->sbver <= 1) {
        u8 h2[16];
        preadAll(f->fd, h2, 16, pos + 8);
        f->so = h2[5];
        f->sl = h2[6];
        checkSizes(f->so, f->sl);
        size_t n = 24 + (f->sbver == 1 ? 4 : 0) + 4 * f->so + (2 * f->so + 24);
        f->sbraw.resize(n);
        preadAll(f->fd, &f->sbraw[0], n, pos);
        Rd r(&f->sbraw[0], n, f->so, f->sl);
        r.skip(16);
        f->gleafK = r.u2();
        f->gnodeK = r.u2();
        f->sbflags = r.u4();
        if (f->sbver == 1) {
            f->chunkK = r.u2();
            r.skip(2);
        }
        u64 b0 = r.addr();
        (void)b0;
        r.addr();   // free space info
        f->eof = r.addr() - f->base;   // stored end-of-file is absolute
        r.addr();   // driver info
        r.addr();   // link name offset
        f->root = r.addr();
    } else if (f->sbver <= 3) {
        u8 h2[4];
        preadAll(f->fd, h2, 4, pos + 8);
        f->so = h2[1];
        f->sl = h2[2];
        checkSizes(f->so, f->sl);
        size_t n = 12 + 4 * f->so + 4;
        f->sbraw.resize(n);
        preadAll(f->fd, &f->sbraw[0], n, pos);
        if (lookup3(&f->sbraw[0], n - 4) != getle(&f->sbraw[n - 4], 4)) {
            fail("superblock checksum mismatch");
        }
        Rd r(&f->sbraw[0], n, f->so, f->sl);
        r.skip(11);
        f->sbflags = r.u1();
        r.addr();
        f->sbext = r.addr();
        f->eof = r.addr() - f->base;
        f->root = r.addr();
        if (f->sbext != UNDEF) {
            NodeP x = f->node(f->sbext);
            if (Msg* m = x->find(M_BTREEK)) {
                Rd k(m->data.data(), m->data.size());
                k.u1();
                f->chunkK = k.u2();
                f->gnodeK = k.u2();
                f->gleafK = k.u2();
            }
            if (Msg* m = x->find(M_SHMTAB)) {
                Rd k(m->data.data(), m->data.size(), f->so, f->sl);
                k.u1();
                const u64 at = k.addr();
                const size_t ni = k.u1(), len = 4 + ni * (14 + 2 * f->so) + 4;
                Bytes tmp;
                const u8* t = f->view(at, len, tmp);
                if (memcmp(t, "SMTB", 4) || lookup3(t, len - 4) != getle(t + len - 4, 4)) {
                    fail("bad shared message table");
                }
                Rd s(t + 4, len - 8, f->so, f->sl);
                for (size_t i = 0; i < ni; i++) {
                    s.skip(2);
                    const u32 types = s.u2();
                    s.skip(4 + 2 + 2 + 2);
                    s.addr();
                    f->shared.push_back(std::make_pair(types, s.addr()));
                }
            }
        }
    } else {
        fail("unsupported superblock version %d", f->sbver);
    }
    if (f->so < 2 || f->so > 8 || f->sl < 2 || f->sl > 8) {
        fail("unsupported offset/length size");
    }
    f->eofSaved = f->eof;
    return f;
}

FileP File::create(const std::string& p, bool excl, u64 userblock) {
    FileP f(new File());
    f->path = p;
    f->rw = true;
#ifdef _WIN32
    f->fd = ::_open(p.c_str(), _O_RDWR | _O_CREAT | _O_BINARY | (excl ? _O_EXCL : _O_TRUNC), 0644);
#else
    f->fd = ::open(p.c_str(), O_RDWR | O_CREAT | (excl ? O_EXCL : O_TRUNC), 0644);
#endif
    if (f->fd < 0) {
        fail("cannot create file '%s'", p.c_str());
    }
    f->so = f->sl = 8;
    if (jdName(p)) {
        f->userblock = 0;
        jdCreate(f.get());
        return f;
    }
    f->sbver = 2;
    f->base = f->sbpos = f->userblock = userblock;
    f->eof = 48;                 // superblock v2 size
    f->sbdirty = true;
    NodeP r = f->newNode(160);
    makeGroup(*r);
    f->root = r->addr;
    f->writeSuper();
    return f;
}

void File::writeSuper() {
    if (eof == eofSaved && !sbdirty) {
        return;      // nothing changed: never touch the superblock
    }
    eofSaved = eof;
    if (sbver <= 1) {
        // patch end-of-file address; drop a stale cached root symbol table
        size_t off = 24 + (sbver == 1 ? 4 : 0) + 2 * so;
        putle(&sbraw[off], eof + base, so);
        if (sbdirty) {
            size_t ce = off + 2 * so + 2 * so;  // after driver info, name offset, header addr
            Msg* m = node(root)->find(M_STAB);
            if (!m) {
                putle(&sbraw[ce], 0, 4);
                memset(&sbraw[ce + 8], 0, 16);
            }
        }
        write(0, sbraw.data(), sbraw.size(), true);
        sbdirty = false;
        return;
    }
    Wr w(so, sl);
    w.raw(SIG, 8);
    w.u1(sbver);
    w.u1(so);
    w.u1(sl);
    w.u1(sbver == 3 ? 0 : sbflags & 0);
    w.addr(base);
    w.addr(sbext);
    w.addr(eof + base);
    w.addr(root);
    w.cksum();
    write(0, w.b.data(), w.size(), true);
    sbdirty = false;
}

void File::flush(bool closing) {
    if (!rw) {
        return;
    }
    if (jw) {
        jdFlush(this, closing);
        return;
    }
    for (auto it = dsets.begin(); it != dsets.end(); ++it) {
        it->second->flush();
    }
    gflush();
    for (auto it = nodes.begin(); it != nodes.end(); ++it) {
        if (it->second->dirty) {
            saveNode(*it->second);
        }
    }
    writeSuper();
    flushTail();
    fitSize();
}

void File::fitSize() {
    const u64 size = diskSize();
    if (size < base + eof || ((shrunk || jw) && size > base + eof)) {
#ifdef _WIN32
        _chsize_s(fd, (long long)(base + eof));
#else
        if (ftruncate(fd, (off_t)(base + eof))) {
            fail("cannot change the size of the file");
        }
#endif
    }
}

void File::close() {
    if (fd < 0) {
        return;
    }
    std::string err;
    if (unnamed) {                  // it did not replace another
        rw = false;
#if !NEOH5_NO_MAPS
        ::unlink(path.c_str());
#endif
    }
    try {
        flush(true);
    } catch (std::exception& e) {
        err = e.what();
    }
#ifndef _WIN32
    if (map) {
        munmap((void*)map, mapsz);
    }
    for (auto& m : oldmaps) {
        munmap((void*)m.first, m.second);
    }
    oldmaps.clear();
    ::close(fd);
#else
    ::_close(fd);
#endif
    map = nullptr;
    fd = -1;
    dsets.clear();
    nodes.clear();
    gheap.clear();
    if (!err.empty()) {
        throw Error(err);
    }
}

FileP File::beside() {
#if NEOH5_NO_MAPS
    return FileP();                 // a file that is open cannot be replaced, or its data are in memory
#else
    char real[PATH_MAX];            // the file itself, not a link to it
    if (!realpath(path.c_str(), real)) {
        return FileP();
    }
    struct stat st;
    FileP t(new File());
    for (int k = 0; k < 100 && t->fd < 0; k++) {
        t->path = std::string(real) + ".new" + std::to_string((long long)getpid()) + "-" + std::to_string(k);
        t->fd = ::open(t->path.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
        if (t->fd < 0 && errno != EEXIST) {
            return FileP();
        }
    }
    if (t->fd < 0) {
        return FileP();
    }
    if (!fstat(fd, &st) && fchmod(t->fd, st.st_mode & 07777)) {
        ::unlink(t->path.c_str());
        return FileP();
    }
    t->rw = true;
    t->unnamed = true;
    return t;
#endif
}
void File::takeName(File& o) {
#if !NEOH5_NO_MAPS
    char real[PATH_MAX];
    if (!realpath(path.c_str(), real) || ::rename(o.path.c_str(), real)) {
        fail("cannot replace '%s'", path.c_str());
    }
    o.unnamed = false;
    o.rw = false;
#else
    (void)o;
#endif
}
void File::adopt(File& o) {
    std::swap(fd, o.fd);
    std::swap(tailat, o.tailat);
    if (map) {                      // what was read through it may still be in use
        oldmaps.emplace_back(map, mapsz);
    }
    map = nullptr;
    mapsz = 0;
}
void File::put(u64 a, const void* buf, size_t n) {
    std::lock_guard<std::mutex> lk(tmtx);
    pwriteAll(fd, buf, n, base + a);
    tailat = std::max(tailat == UNDEF ? 0 : tailat, base + a + n);
}

/* ---------------------------------------------------------------- object headers */
Msg* Node::find(u16 type, int nth) {
    for (size_t i = 0; i < msgs.size(); i++)
        if (msgs[i].type == type && nth-- == 0) {
            return &msgs[i];
        }
    return nullptr;
}
void Node::add(u16 type, const Bytes& d, u8 fl) {
    aok = aok && type != M_ATTR;
    Msg m;
    m.type = type;
    m.flags = fl;
    m.data = d;
    msgs.push_back(std::move(m));
    dirty = true;
}
void Node::drop(u16 type) {
    aok = false;
    size_t j = 0;
    for (size_t i = 0; i < msgs.size(); i++)
        if (msgs[i].type != type) {
            msgs[j++] = msgs[i];
        }
    if (j != msgs.size()) {
        dirty = true;
    }
    msgs.resize(j);
}
u32 Node::refs() {
    if (ver == 1) {
        return nref;
    }
    Msg* m = find(M_REFCNT);
    return (m && m->data.size() >= 5) ? (u32)getle(&m->data[1], 4) : 1;
}
void Node::setRefs(u32 n) {
    if (ver == 1) {
        nref = n;
    } else {
        drop(M_REFCNT);
        if (n != 1) {
            Bytes b(5, 0);
            putle(&b[1], n, 4);
            add(M_REFCNT, b);
        }
    }
    dirty = true;
}

NodeKind Node::kind() {
    NodeKind k = N_UNKNOWN;
    for (size_t i = 0; i < msgs.size(); i++) {
        switch (msgs[i].type) {
            case M_LAYOUT:
                return N_DATASET;
            case M_STAB:
            case M_LINFO:
            case M_LINK:
                return N_GROUP;         // it can have very many messages, one for each link
            case M_DTYPE:
                k = N_TYPE;
                break;
            case M_GINFO:
                k = k == N_UNKNOWN ? N_GROUP : k;
                break;
            default:
                break;
        }
    }
    return k;
}

/* the most continuation blocks one object header may chain (real files use a few) */
static const size_t kMaxContinuations = 65536;

static void parseMsgs(Node& n, const u8* p, u64 size, std::vector<std::pair<u64, u64> >& todo) {
    const size_t len = memsz(size);
    Rd r(p, len, n.f->so, n.f->sl);
    int hs = n.ver == 1 ? 8 : 4 + ((n.oflags & 4) ? 2 : 0);
    while (r.left() >= memsz(hs)) {
        Msg m;
        size_t sz;
        if (n.ver == 1) {
            m.type = r.u2();
            sz = r.u2();
            m.flags = r.u1();
            r.skip(3);
        } else {
            m.type = r.u1();
            sz = r.u2();
            m.flags = r.u1();
            if (n.oflags & 4) {
                m.corder = r.u2();
            }
        }
        r.need(sz);
        m.data.assign(r.p, r.p + sz);
        r.skip(sz);
        if (m.type == M_CONT) {
            Rd c(m.data.data(), m.data.size(), n.f->so, n.f->sl);
            u64 a = c.addr();
            u64 l = c.len();
            todo.push_back(std::make_pair(a, l));
        } else if (m.type != M_NIL) {
            if ((m.flags & 2) && !(m.type == M_DTYPE && m.data.size() > 1 && m.data[1] != 1)) {
                m.data = sharedMsg(n.f, m.type, m.data);          // a committed datatype stays a reference
                m.flags &= ~2;
            }
            n.msgs.push_back(std::move(m));
        }
    }
}

NodeP File::node(u64 addr) {
    auto it = nodes.find(addr);
    if (it != nodes.end()) {
        return it->second;
    }
    if (jd) {
        return jdNode(this, addr);
    }
    if (addr == UNDEF || addr >= eof + (1ull << 40)) {
        fail("invalid object address");
    }
    NodeP n = std::make_shared<Node>(this, addr);
    n->msgs.reserve(8);
    Bytes tmp;
    const u8* h = view(addr, 16, tmp);
    std::vector<std::pair<u64, u64> > todo;
    if (!memcmp(h, "OHDR", 4)) {
        n->ver = 2;
        n->oflags = h[5];
        size_t pre = 6;
        Bytes t2;
        const u8* q = view(addr, 6 + ((n->oflags & 0x20) ? 16 : 0) + ((n->oflags & 0x10) ? 4 : 0) + (1 << (n->oflags & 3)), t2);
        if (n->oflags & 0x20) {
            for (int i = 0; i < 4; i++) {
                n->times[i] = (u32)getle(q + pre + 4 * i, 4);
            }
            pre += 16;
        }
        if (n->oflags & 0x10) {
            pre += 4;
        }
        int csz = 1 << (n->oflags & 3);
        u64 c0 = getle(q + pre, csz);
        pre += csz;
        Bytes t3;
        const u8* all = view(addr, pre + c0 + 4, t3);
        if (lookup3(all, memsz(pre + c0)) != getle(all + pre + c0, 4)) {
            fail("object header checksum mismatch at %llu", (unsigned long long)addr);
        }
        n->blocks.push_back(std::make_pair(addr + pre, c0));
        parseMsgs(*n, all + pre, c0, todo);
        for (size_t i = 0; i < todo.size(); i++) {
            /* a continuation holds its signature and checksum (8 bytes); a looping chain of
               continuations is cut off */
            if (todo[i].second < 8 || i >= kMaxContinuations) {
                fail("bad continuation block");
            }
            Bytes t4;
            const u8* c = view(todo[i].first, todo[i].second, t4);
            if (memcmp(c, "OCHK", 4)) {
                fail("bad continuation block");
            }
            n->blocks.push_back(std::make_pair(todo[i].first + 4, todo[i].second - 8));
            parseMsgs(*n, c + 4, todo[i].second - 8, todo);
        }
    } else if (h[0] == 1) {
        n->ver = 1;
        n->nref = (u32)getle(h + 4, 4);
        u64 c0 = getle(h + 8, 4);
        Bytes t3;
        const u8* all = view(addr + 16, c0, t3);
        n->blocks.push_back(std::make_pair(addr + 16, c0));
        parseMsgs(*n, all, c0, todo);
        for (size_t i = 0; i < todo.size(); i++) {
            if (i >= kMaxContinuations) {
                fail("bad continuation block");
            }
            Bytes t4;
            const u8* c = view(todo[i].first, todo[i].second, t4);
            n->blocks.push_back(todo[i]);
            parseMsgs(*n, c, todo[i].second, todo);
        }
    } else {
        fail("unknown object header at %llu", (unsigned long long)addr);
    }
    nodes[addr] = n;
    return n;
}

NodeP File::newNode(size_t reserve) {
    if (!rw) {
        fail("file is read-only");
    }
    if (jw) {
        const u64 id = jdNewId(this);
        NodeP n(new Node(this, id));
        n->dirty = true;
        n->fresh = true;
        nodes[id] = n;
        return n;
    }
    size_t c0 = reserve < 40 ? 40 : reserve;
    int code = c0 < 256 ? 0 : (c0 < 65536 ? 1 : 2);
    size_t pre = 6 + (1 << code);
    u64 a = alloc(pre + c0 + 4);
    NodeP n(new Node(this, a));
    n->ver = 2;
    n->oflags = (u8)code;
    n->blocks.push_back(std::make_pair(a + pre, (u64)c0));
    n->dirty = true;
    n->fresh = true;
    nodes[a] = n;
    return n;
}

void File::saveNode(Node& n) {
    std::vector<Msg> dense;
    const bool spill = n.ver > 1 && attrsTooLarge(n);
    if (spill) {
        dense = denseAttrMsgs(n);
    }
    const std::vector<Msg>& msgs = spill ? dense : n.msgs;
    for (size_t k = 0; k < msgs.size(); k++)
        if (msgs[k].data.size() > 65528) {    // its size is stored in 16 bits
            fail("object header message of type %d is too large (%zu bytes)", msgs[k].type, msgs[k].data.size());
        }
    int hs = n.ver == 1 ? 8 : 4 + ((n.oflags & 4) ? 2 : 0);
    size_t contsz = hs + so + sl;
    auto msz = [&](const Msg & m) -> size_t {
        size_t d = m.data.size();
        if (n.ver == 1) {
            d = (d + 7) / 8 * 8;
        }
        return hs + d;
    };
    std::vector<Bytes> out;
    size_t nmsg = 0, i = 0;
    for (size_t b = 0; ; b++) {
        if (b >= n.blocks.size()) {
            size_t rest = 0;
            for (size_t k = i; k < msgs.size(); k++) {
                rest += msz(msgs[k]);
            }
            u64 extra = n.ver == 1 ? 0 : 8;
            u64 sz = rest + 64 + rest / 4;
            if (n.ver == 1) {
                sz = (sz + 7) / 8 * 8;
            }
            u64 a = alloc(sz + extra);
            n.blocks.push_back(std::make_pair(a + (n.ver == 1 ? 0 : 4), sz));
        }
        u64 cap = n.blocks[b].second;
        Wr w(so, sl);
        w.b.reserve(memsz(cap));
        auto hdr = [&](u16 type, size_t sz, u8 fl, u16 co) {
            if (n.ver == 1) {
                w.u2(type);
                w.u2(sz);
                w.u1(fl);
                w.zeros(3);
            } else {
                w.u1(type);
                w.u2(sz);
                w.u1(fl);
                if (n.oflags & 4) {
                    w.u2(co);
                }
            }
        };
        while (i < msgs.size()) {
            size_t need = msz(msgs[i]);
            size_t room = memsz(cap - w.size() - (i + 1 < msgs.size() ? contsz : 0));
            if (need > room && !(i + 1 == msgs.size() && need <= cap - w.size())) {
                break;
            }
            const Msg& m = msgs[i];
            size_t d = need - hs;
            hdr(m.type, d, m.flags, m.corder);
            w.raw(m.data.data(), m.data.size());
            w.zeros(d - m.data.size());
            nmsg++;
            i++;
        }
        bool more = i < msgs.size();
        if (more) {
            if (cap - w.size() < contsz) {
                fail("object header chunk too small");
            }
            // continuation to next block (allocated lazily above on next pass)
            if (b + 1 >= n.blocks.size()) {
                size_t rest = 0;
                for (size_t k = i; k < msgs.size(); k++) {
                    rest += msz(msgs[k]);
                }
                u64 sz = rest + contsz + 64 + rest / 4;
                if (n.ver == 1) {
                    sz = (sz + 7) / 8 * 8;
                }
                u64 a = alloc(sz + (n.ver == 1 ? 0 : 8));
                n.blocks.push_back(std::make_pair(a + (n.ver == 1 ? 0 : 4), sz));
            }
            u64 na = n.blocks[b + 1].first - (n.ver == 1 ? 0 : 4);
            u64 nl = n.blocks[b + 1].second + (n.ver == 1 ? 0 : 8);
            hdr(M_CONT, so + sl, 0, 0);
            w.addr(na);
            w.len(nl);
            nmsg++;
        }
        size_t left = memsz(cap - w.size());
        if (left >= memsz(hs)) {
            hdr(M_NIL, left - hs, 0, 0);
            w.zeros(left - hs);
            nmsg++;
        } else {
            w.zeros(left);
        }
        out.push_back(std::move(w.b));
        if (!more) {
            n.blocks.resize(b + 1);
            break;
        }
    }
    // write blocks
    for (size_t b = 0; b < out.size(); b++) {
        if (n.ver == 1) {
            if (b == 0) {
                Wr h(so, sl);
                h.u1(1);
                h.u1(0);
                h.u2(nmsg);
                h.u4(n.nref);
                h.u4(n.blocks[0].second);
                h.zeros(4);
                write(n.addr, h.b.data(), h.size(), true);
            }
            write(n.blocks[b].first, out[b].data(), out[b].size(), true);
        } else if (b == 0) {
            Wr h(so, sl);
            h.sig("OHDR");
            h.u1(2);
            h.u1(n.oflags);
            if (n.oflags & 0x20)
                for (int t = 0; t < 4; t++) {
                    h.u4(n.times[t]);
                }
            if (n.oflags & 0x10) {
                Bytes tmp;
                const u8* q = view(n.addr + h.size(), 4, tmp);
                h.raw(q, 4);
            }
            h.u(n.blocks[0].second, 1 << (n.oflags & 3));
            h.b.reserve(h.size() + out[0].size() + 4);
            h.raw(out[0].data(), out[0].size());
            h.cksum();
            write(n.addr, h.b.data(), h.size(), true);
        } else {
            Wr h(so, sl);
            h.sig("OCHK");
            h.raw(out[b].data(), out[b].size());
            h.cksum();
            write(n.blocks[b].first - 4, h.b.data(), h.size(), true);
        }
    }
    n.dirty = false;
}

/* ---------------------------------------------------------------- global heap */
static void gfinish(File& f);

struct GCol {
    Bytes raw;
    std::vector<std::pair<size_t, size_t> > obj;      // by index: offset and size; offset 0: none
};

static std::shared_ptr<GCol> loadCollection(File* f, u64 col) {
    const int sl = f->sl;
    std::shared_ptr<GCol> g(new GCol());
    Bytes tmp;
    const u8* h = f->view(col, 8 + sl, tmp);
    if (memcmp(h, "GCOL", 4)) {
        fail("bad global heap collection");
    }
    u64 sz = getle(h + 8, sl);
    if (sz > f->fileSize()) {
        fail("global heap collection is larger than the file");
    }
    g->raw.resize(memsz(sz));
    f->read(col, g->raw.data(), sz);
    Rd r(g->raw.data(), g->raw.size(), f->so, sl);
    r.skip(8 + sl);
    while (r.left() >= memsz(8 + sl)) {
        u32 i = r.u2();
        r.skip(6);
        u64 n = r.len();
        if (i == 0) {
            break;
        }
        if (n > r.left()) {
            fail("corrupt global heap");
        }
        if (i >= g->obj.size()) {
            g->obj.resize(i + 1);
        }
        g->obj[i] = std::make_pair(r.pos(), memsz(n));
        r.skip(std::min<u64>(r.left(), (n + 7) / 8 * 8));
    }
    return g;
}

void File::gref(u64 col, u32 idx, HeapRef& o) {
    if (o.col != col || !o.hold) {
        o.hold.reset();
        o.col = col;
        if (jd || jw) {
            o.p = jdHeap(this, col, idx, o.own);
            o.n = idx;
            return;
        }
        std::lock_guard<std::mutex> lk(gmtx);
        if (col == gcol && !gbuf.empty()) {     // collection still being written
            Rd r(gbuf.data(), gused, so, sl);
            r.skip(8 + sl);
            while (r.left() >= memsz(8 + sl)) {
                u32 i = r.u2();
                r.skip(6);
                u64 n = r.len();
                if (i == idx) {
                    if (n > r.left()) {
                        fail("corrupt global heap");
                    }
                    o.own.assign(r.p, r.p + n);
                    o.p = o.own.data();
                    o.n = o.own.size();
                    return;
                }
                r.skip((n + 7) / 8 * 8);
            }
            fail("global heap object not found");
        }
        std::shared_ptr<GCol>& g = gheap[col];
        if (!g) {
            g = loadCollection(this, col);
        }
        o.hold = g;
    }
    if (idx >= o.hold->obj.size() || !o.hold->obj[idx].first) {
        fail("global heap object %u not found", idx);
    }
    o.p = o.hold->raw.data() + o.hold->obj[idx].first;
    o.n = o.hold->obj[idx].second;
}

Bytes File::gget(u64 col, u32 idx) {
    HeapRef r;
    gref(col, idx, r);
    return Bytes(r.p, r.p + r.n);
}

void File::gput(const u8* data, size_t n, u64& col, u32& idx) {
    if (jw) {
        col = jdText(this, data, n);
        idx = (u32)n;
        return;
    }
    std::lock_guard<std::mutex> lk(gmtx);
    size_t need = 8 + sl + (n + 7) / 8 * 8;
    if (gcol == UNDEF || gused + need > gbuf.size() || gnext == 0xffff) {
        if (gcol != UNDEF) {
            gfinish(*this);
        }
        size_t sz = std::max<size_t>(4096, need + 8 + sl + 8 + sl);
        sz = (sz + 4095) / 4096 * 4096;
        gcol = alloc(sz);
        gbuf.assign(sz, 0);
        memcpy(&gbuf[0], "GCOL", 4);
        gbuf[4] = 1;
        putle(&gbuf[8], sz, sl);
        gused = 8 + sl;
        gnext = 1;
    }
    u8* p = &gbuf[gused];
    putle(p, gnext, 2);
    putle(p + 2, 1, 2);
    putle(p + 8, n, sl);
    if (n) {
        memcpy(p + 8 + sl, data, n);
    }
    gused += need;
    col = gcol;
    idx = gnext++;
}

void File::gflush() {
    std::lock_guard<std::mutex> lk(gmtx);
    gfinish(*this);
}

static void gfinish(File& f) {
    if (f.gcol == UNDEF) {
        return;
    }
    size_t left = f.gbuf.size() - f.gused;
    if (left >= memsz(8 + f.sl)) {
        u8* p = &f.gbuf[f.gused];
        memset(p, 0, 8);
        putle(p + 8, left, f.sl);
    }
    f.write(f.gcol, f.gbuf.data(), f.gbuf.size(), true);
    f.gheap.erase(f.gcol);
    f.gcol = UNDEF;
    f.gbuf.clear();
    f.gused = 0;
}

} // namespace nh5
