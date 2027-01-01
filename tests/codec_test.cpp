/*
 * The DEFLATE and byte-shuffle code behind the filters (src/jdai), called directly: every level,
 * sizes around its block limits, one and several threads, damaged streams. Streams that zlib made
 * (NAME.z and NAME.gz with the data in NAME.raw) are read; run_tests.py reads those written here.
 * usage: codec_test directory name...
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "jdai/codec.hpp"
#include "threads.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

using namespace jdai;
using codec::Bytes;

static int checks = 0, failures = 0;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

template <class F> static bool refused(F f) {
    try {
        f();
    } catch (codec::BadData&) {
        return true;
    }
    return false;
}

/* 0: numbers that repeat, 1: noise, 2: small steps, 3: one value, 4: text-like */
static Bytes sample(int kind, size_t n) {
    Bytes v(n);
    uint32_t x = 12345;
    for (size_t i = 0; i < n; i++) {
        x = x * 1664525u + 1013904223u;
        v[i] = (uint8_t)(kind == 0 ? (i * i) >> 12 : kind == 1 ? x >> 24 : kind == 2 ? i / 50 + (x >> 31) : kind == 3 ? 7 : "etaoin shrdlu"[(x >> 20) % 13]);
    }
    return v;
}

static Bytes load(const std::string& name) {
    std::ifstream f(name.c_str(), std::ios::binary);
    CHECK(f.good());
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static void save(const std::string& name, const Bytes& v) {
    std::ofstream f(name.c_str(), std::ios::binary);
    f.write((const char*)v.data(), (std::streamsize)v.size());
}

/* a stream read in every way there is */
static void inflates(const Bytes& z, const Bytes& want) {
    CHECK(codec::zlib_decompress(z.data(), z.size()) == want);
    Bytes out(want.size() + 1);
    CHECK(codec::zlib_decompress_into(z.data(), z.size(), out.data(), want.size()));
    out.pop_back();
    CHECK(out == want);
    for (size_t es = 2; es <= 8 && want.size() >= 8 && want.size() % 8 == 0; es *= 2) {
        Bytes back(want.size());
        codec::unshuffle_bytes(want.data(), back.data(), want.size() / es, es);
        CHECK(codec::zlib_decompress_into(z.data(), z.size(), out.data(), want.size(), es) && out == back);
    }
    if (!want.empty()) {
        out.resize(want.size() + 9);
        CHECK(!codec::zlib_decompress_into(z.data(), z.size(), out.data(), out.size()));
        bool whole = false;                 /* too long by one byte: refused, or reported as another size */
        refused([&]() { whole = codec::zlib_decompress_into(z.data(), z.size(), out.data(), want.size() - 1); });
        CHECK(!whole);
    }
}

static void round_trips(const std::string& dir) {
    const size_t sizes[] = {0, 1, 3, 100, 65535, 65536, 70000, (1u << 20) + 1, 5u << 20};
    for (int threads = 1; threads <= 4; threads += 3) {
        set_threads(threads);
        for (int kind = 0; kind < 5; kind++) {
            for (size_t n : sizes) {
                const Bytes in = sample(kind, n);
                for (int level = 0; level <= 9; level++) {
                    if (n > 100000 && level != 0 && level != 1 && level != 6) {
                        continue;
                    }
                    codec::ParallelOptions o;
                    o.level = level;
                    o.nthread = threads;
                    o.filtered = level == 6 && kind == 2;
                    const Bytes z = codec::zlib_compress(in.data(), n, o), g = codec::gzip_compress(in.data(), n, o);
                    inflates(z, in);
                    CHECK(codec::gzip_decompress(g.data(), g.size()) == in);
                    CHECK(z.size() <= n + n / 1000 + 100);
                    if (threads == 4 && (level == 6 || n == 65536)) {
                        const std::string name = dir + "/out_" + std::to_string(kind) + "_" + std::to_string(n) + "_" + std::to_string(level);
                        save(name + ".z", z);
                        save(name + ".gz", g);
                        save(name + ".raw", in);
                    }
                }
            }
        }
    }
    set_threads(0);
}

static void from_zlib(const std::string& dir, const std::string& name) {
    const Bytes want = load(dir + "/" + name + ".raw"), z = load(dir + "/" + name + ".z"), g = load(dir + "/" + name + ".gz");
    const size_t old = codec::set_parallel_inflate_min(64 << 10);
    for (int threads = 1; threads <= 4; threads++) {
        set_threads(threads);
        inflates(z, want);
        CHECK(codec::gzip_decompress(g.data(), g.size()) == want);
    }
    set_threads(0);
    CHECK(codec::set_parallel_inflate_min(old) == (64 << 10));
}

static void shuffles() {
    for (size_t es = 1; es <= 17; es++) {
        for (size_t count : {size_t(0), size_t(1), size_t(15), size_t(33), size_t(1000), size_t(200001)}) {
            const Bytes in = sample(1, count * es + 1);     /* and from an odd address */
            Bytes a(count * es + 1), b(count * es + 1), want(count * es + 1);
            for (size_t i = 0; i < count; i++) {
                for (size_t k = 0; k < es; k++) {
                    want[1 + k * count + i] = in[1 + i * es + k];
                }
            }
            codec::shuffle_bytes(&in[1], a.data() + 1, count, es);
            CHECK(a == want);
            codec::unshuffle_bytes(a.data() + 1, b.data() + 1, count, es);
            CHECK(!memcmp(b.data() + 1, in.data() + 1, count * es));
            std::vector<const uint8_t*> planes(es);
            for (size_t k = 0; k < es; k++) {
                planes[k] = a.data() + 1 + k * count;
            }
            codec::unshuffle_planes(planes.data(), b.data(), count, es);
            CHECK(!memcmp(b.data(), in.data() + 1, count * es));
        }
    }
}

static void checksums() {
    const Bytes t = {'1', '2', '3', '4', '5', '6', '7', '8', '9'}, in = sample(1, 9 << 20);
    CHECK(codec::adler32(t.data(), 9) == 0x091e01deu && codec::crc32(t.data(), 9) == 0xcbf43926u);
    CHECK(codec::crc32(&t[4], 5, codec::crc32(&t[0], 4)) == 0xcbf43926u);
    const uint32_t whole = codec::adler32(in.data(), in.size());
    CHECK(codec::adler32_parallel(in.data(), in.size(), 3) == whole && codec::adler32_parallel(in.data(), in.size(), 0) == whole);
    for (size_t k : {size_t(1), size_t(31), size_t(5553), size_t(65521), size_t(1000000)}) {
        CHECK(codec::adler32(&in[k], in.size() - k, codec::adler32(in.data(), k)) == whole);
        CHECK(codec::adler32_combine(codec::adler32(in.data(), k), codec::adler32(&in[k], in.size() - k), in.size() - k) == whole);
    }
    CHECK(codec::zlibmt_block_bytes(0) == (256u << 10) && codec::zlibmt_block_bytes(size_t(1) << 30) == (4u << 20));
}

/* every byte of a stream changed, or the end cut off */
static void damaged() {
    for (int kind = 0; kind < 5; kind++) {
        const Bytes in = sample(kind, 3000);
        for (int level = 0; level <= 6; level += 3) {
            codec::ParallelOptions o;
            o.level = level;
            const Bytes zs[2] = {codec::zlib_compress(in.data(), in.size(), o), codec::gzip_compress(in.data(), in.size(), o)};
            for (int gz = 0; gz < 2; gz++) {
                auto read = [&](const Bytes& z) {
                    return gz ? codec::gzip_decompress(z.data(), z.size(), 100000) : codec::zlib_decompress(z.data(), z.size(), 100000);
                };
                int wrong = 0;
                for (size_t i = 0; i < zs[gz].size(); i++) {
                    if (gz && i >= 3 && i < 10) {
                        continue;                       /* flags, time and system: nothing about the data */
                    }
                    for (int m : {1, 0x80, 0xff}) {
                        Bytes z = zs[gz];
                        z[i] = (uint8_t)(z[i] ^ m);
                        /* the same: only bits that fill a byte up changed; or the few changes Adler-32 can't see */
                        bool same = true;
                        refused([&]() {
                            const Bytes out = read(z);
                            same = out == in || (!gz && codec::adler32(out.data(), out.size()) == codec::adler32(in.data(), in.size()));
                        });
                        wrong += !same;
                    }
                }
                CHECK(wrong == 0);
                for (size_t n = 0; n < zs[gz].size(); n += n < 40 ? 1 : 97) {
                    const Bytes z(zs[gz].begin(), zs[gz].begin() + (long)n);
                    CHECK(refused([&]() { read(z); }));
                }
                CHECK(refused([&]() { gz ? codec::gzip_decompress(zs[1].data(), zs[1].size(), 2000) : codec::zlib_decompress(zs[0].data(), zs[0].size(), 2000); }));
            }
        }
    }
    const Bytes dictionary = {0x78, 0xbb, 0, 0, 0, 1, 3, 0, 0, 0, 0, 1};
    CHECK(refused([&]() { codec::zlib_decompress(dictionary.data(), dictionary.size()); }));
    Bytes out(4);
    CHECK(refused([&]() { codec::zlib_decompress_into(dictionary.data(), dictionary.size(), out.data(), 4); }));
    CHECK(refused([&]() { codec::zlib_decompress_into(out.data(), 4, out.data(), 4); }));
}

static void headers() {
    const Bytes in = sample(4, 500), g = codec::gzip_compress(in.data(), in.size());
    Bytes m(g.begin(), g.begin() + 10), two = g;
    m[3] = 2 | 4 | 8 | 16;
    for (char c : std::string("\3\0xyzname\0comment\0??", 20)) {        /* extra field, name, comment, checksum */
        m.push_back((uint8_t)c);
    }
    const size_t head = m.size();
    m.insert(m.end(), g.begin() + 10, g.end());
    CHECK(codec::gzip_decompress(m.data(), m.size()) == in);
    for (size_t n = 18; n < head; n++) {
        CHECK(refused([&]() { codec::gzip_decompress(m.data(), n); }));
    }
    two.insert(two.end(), m.begin(), m.end());                          /* two members are one file */
    Bytes twice = in;
    twice.insert(twice.end(), in.begin(), in.end());
    CHECK(codec::gzip_decompress(two.data(), two.size()) == twice);
    Bytes raw;
    codec::deflate_raw(in.data(), in.size(), 0, false, raw);            /* stored, then the same compressed */
    codec::deflate_raw(in.data(), in.size(), 9, true, raw);
    size_t used = 0;
    raw.push_back(99);
    CHECK(codec::inflate_raw(raw.data(), raw.size(), &used) == twice && used == raw.size() - 1);
}

static void threading() {
    std::vector<int> done(100), share(100);
    set_threads(8);
    parallel_jobs(2, [&](size_t k) { share[k] = jdai::threads(); });
    CHECK(share[0] == 4 && share[1] == 4);
    parallel_jobs(100, [&](size_t k) { done[k]++; share[k] = jdai::threads(); });
    for (int k = 0; k < 100; k++) {
        CHECK(done[k] == 1 && share[k] == 1);
    }
    CHECK(refused([&]() { parallel_jobs(50, [&](size_t k) { if (k == 7) { throw codec::BadData("x"); } }); }));
    CHECK(refused([&]() { fork_join(3, [&](size_t k) { if (k == 2) { throw codec::BadData("x"); } }); }));
    set_threads(1);
    parallel_jobs(3, [&](size_t k) { done[k]++; });
    CHECK(done[2] == 2 && jdai::threads() == 1);
    set_threads(0);
    CHECK(jdai::threads() >= 1 && jdai::threads() <= 8);
    CHECK(stack_guard([]() { return 5; }) == 5 && stack_hop([]() { return 6; }) == 6);
    CHECK(refused([]() { stack_hop([]() { throw codec::BadData("x"); }); }));
}

int main(int argc, char** argv) {
    const std::string dir = argv[1];
    checksums();
    shuffles();
    round_trips(dir);
    damaged();
    headers();
    threading();
    for (int i = 2; i < argc; i++) {
        from_zlib(dir, argv[i]);
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
