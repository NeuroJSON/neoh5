/*
 * Speed of common HDF5 work, through the HDF5 C API only: the same program is built against
 * libhdf5 (-DUSE_HDF5) and against NeoH5, so both do exactly the same calls.
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 *
 *   bench_hdf5 FOLDER EXTENSION REPEATS [CASE...]
 *
 * Each line of output: case, best time to write [ms], best time to read [ms], size of the file.
 * Every value read is compared with what was written; the comparison is not timed. Files go to
 * FOLDER; a folder in memory (/dev/shm) measures the library, not the disk.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
    #include <windows.h>
#else
    #include <time.h>
#endif
#ifdef USE_HDF5
    #include <hdf5.h>
#else
    #include "neoh5_hdf5.h"
    #ifdef BENCH_THREADS
        #include "neoh5.h"
    #endif
#endif

static double now(void) {
#ifdef _WIN32
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return 1e3 * (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return 1e3 * (double)t.tv_sec + 1e-6 * (double)t.tv_nsec;
#endif
}

#define OK(x) do { if ((long long)(x) < 0) { printf("FAILED: %s (line %d)\n", #x, __LINE__); exit(1); } } while (0)
#define SAME(a, b, n) do { if (memcmp(a, b, n)) { printf("WRONG VALUES (line %d)\n", __LINE__); exit(1); } } while (0)

static char g_path[1000];
static double* g_field;      /* a smooth field with a little noise, rounded as measured data are */
static double* g_noise;      /* random mantissas: hardly compressible */
static int* g_count;         /* small integers */
static void* g_out;          /* what is read */
enum { NY = 4000, NX = 8000 };
#define NN ((size_t)NY * NX)

static unsigned long long g_seed = 88172645463325252ull;
static double rnd(void) {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    g_seed ^= g_seed << 17;
    return (double)(g_seed >> 11) / 9007199254740992.0;
}

static void prepare(void) {
    size_t k;
    g_field = (double*)malloc(NN * 8);
    g_noise = (double*)malloc(NN * 8);
    g_count = (int*)malloc(NN * 4);
    g_out = malloc(NN * 8);
    for (k = 0; k < NN; k++) {
        const double y = (double)(k / NX), x = (double)(k % NX);
        g_field[k] = floor(4096 * (sin(x / 300) * cos(y / 200) + 0.01 * rnd())) / 4096;
        g_noise[k] = rnd();
        g_count[k] = (int)(40 * rnd() * rnd()) + (int)(x / 500);
    }
    memset(g_out, 1, NN * 8);
}

static hid_t create(void) {
    hid_t f = H5Fcreate(g_path, H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    OK(f);
    return f;
}

static hid_t open_(void) {
    hid_t f = H5Fopen(g_path, H5F_ACC_RDONLY, H5P_DEFAULT);
    OK(f);
    return f;
}

static void put(hid_t f, const char* name, hid_t ft, hid_t mt, int nd, const hsize_t* dim, hid_t dcpl, const void* p) {
    hid_t s = nd ? H5Screate_simple(nd, dim, NULL) : H5Screate(H5S_SCALAR), d = H5Dcreate2(f, name, ft, s, H5P_DEFAULT, dcpl, H5P_DEFAULT);
    OK(d);
    OK(H5Dwrite(d, mt, H5S_ALL, H5S_ALL, H5P_DEFAULT, p));
    OK(H5Dclose(d));
    OK(H5Sclose(s));
}

static void get(hid_t f, const char* name, hid_t mt, void* p) {
    hid_t d = H5Dopen2(f, name, H5P_DEFAULT);
    OK(d);
    OK(H5Dread(d, mt, H5S_ALL, H5S_ALL, H5P_DEFAULT, p));
    OK(H5Dclose(d));
}

/* one rectangular part */
static void part(hid_t d, hid_t mt, int nd, const hsize_t* start, const hsize_t* count, const hsize_t* stride, void* p, int write) {
    hid_t s = H5Dget_space(d), m;
    hsize_t n = 1;
    int k;
    for (k = 0; k < nd; k++) {
        n *= count[k];
    }
    m = H5Screate_simple(1, &n, NULL);
    OK(H5Sselect_hyperslab(s, H5S_SELECT_SET, start, stride, count, NULL));
    OK(write ? H5Dwrite(d, mt, m, s, H5P_DEFAULT, p) : H5Dread(d, mt, m, s, H5P_DEFAULT, p));
    OK(H5Sclose(m));
    OK(H5Sclose(s));
}

/* ---- the cases: write(), read(), check() ---- */
static const hsize_t g_dim[2] = {NY, NX};

static void contig_w(void) {
    hid_t f = create();
    put(f, "x", H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, 2, g_dim, H5P_DEFAULT, g_noise);
    OK(H5Fclose(f));
}
static void contig_r(void) {
    hid_t f = open_();
    get(f, "x", H5T_NATIVE_DOUBLE, g_out);
    OK(H5Fclose(f));
}
static void contig_c(void) {
    SAME(g_out, g_noise, NN * 8);
}

/* columns, every third row, and single values of a contiguous dataset */
static void slab_r(void) {
    hid_t f = open_(), d = H5Dopen2(f, "x", H5P_DEFAULT);
    double* p = (double*)g_out;
    hsize_t k;
    for (k = 0; k < 200; k++) {
        const hsize_t st[2] = {0, 31 * k}, ct[2] = {NY, 1};
        part(d, H5T_NATIVE_DOUBLE, 2, st, ct, NULL, p, 0);
        p += NY;
    }
    {
        const hsize_t st[2] = {1, 100}, ct[2] = {1300, 5000}, by[2] = {3, 1};
        part(d, H5T_NATIVE_DOUBLE, 2, st, ct, by, p, 0);
    }
    OK(H5Dclose(d));
    OK(H5Fclose(f));
}
static void slab_c(void) {
    const double* p = (const double*)g_out;
    size_t k, i;
    for (k = 0; k < 200; k++) {
        for (i = 0; i < NY; i++) {
            SAME(p, g_noise + i * NX + 31 * k, 8);
            p++;
        }
    }
    for (i = 0; i < 1300; i++) {
        SAME(p, g_noise + (1 + 3 * i) * NX + 100, 5000 * 8);
        p += 5000;
    }
}
static void points_r(void) {
    hid_t f = open_(), d = H5Dopen2(f, "x", H5P_DEFAULT);
    size_t k;
    for (k = 0; k < 20000; k++) {
        const hsize_t st[2] = {(k * 7919) % NY, (k * 104729) % NX}, ct[2] = {1, 1};
        part(d, H5T_NATIVE_DOUBLE, 2, st, ct, NULL, (double*)g_out + k, 0);
    }
    OK(H5Dclose(d));
    OK(H5Fclose(f));
}
static void points_c(void) {
    size_t k;
    for (k = 0; k < 20000; k++) {
        SAME((double*)g_out + k, g_noise + (k * 7919) % NY * NX + (k * 104729) % NX, 8);
    }
}

static hid_t layout(hsize_t cy, hsize_t cx, int shuffle, int level, int fletcher) {
    const hsize_t c[2] = {cy, cx};
    hid_t p = H5Pcreate(H5P_DATASET_CREATE);
    OK(H5Pset_chunk(p, 2, c));
    if (shuffle) {
        OK(H5Pset_shuffle(p));
    }
    if (level) {
        OK(H5Pset_deflate(p, (unsigned)level));
    }
    if (fletcher) {
        OK(H5Pset_fletcher32(p));
    }
    return p;
}

static void chunk_w(void) {
    hid_t f = create(), p = layout(250, 500, 0, 0, 0);
    put(f, "x", H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, 2, g_dim, p, g_noise);
    OK(H5Pclose(p));
    OK(H5Fclose(f));
}
static void chunksum_w(void) {
    hid_t f = create(), p = layout(250, 500, 0, 0, 1);
    put(f, "x", H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, 2, g_dim, p, g_noise);
    OK(H5Pclose(p));
    OK(H5Fclose(f));
}
static void gzip_w(void) {
    hid_t f = create(), p = layout(250, 500, 0, 4, 0);
    put(f, "x", H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, 2, g_dim, p, g_field);
    OK(H5Pclose(p));
    OK(H5Fclose(f));
}
static void shufzip_w(void) {
    hid_t f = create(), p = layout(250, 500, 1, 4, 0);
    put(f, "x", H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, 2, g_dim, p, g_field);
    OK(H5Pclose(p));
    OK(H5Fclose(f));
}
static void zip_c(void) {
    SAME(g_out, g_field, NN * 8);
}
static void intzip_w(void) {
    hid_t f = create(), p = layout(250, 500, 1, 4, 0);
    put(f, "x", H5T_STD_I32LE, H5T_NATIVE_INT, 2, g_dim, p, g_count);
    OK(H5Pclose(p));
    OK(H5Fclose(f));
}
static void intzip_r(void) {
    hid_t f = open_();
    get(f, "x", H5T_NATIVE_INT, g_out);
    OK(H5Fclose(f));
}
static void intzip_c(void) {
    SAME(g_out, g_count, NN * 4);
}

/* rows and columns of a compressed dataset, one at a time */
static void zipslab_r(void) {
    hid_t f = open_(), d = H5Dopen2(f, "x", H5P_DEFAULT);
    double* p = (double*)g_out;
    hsize_t k;
    for (k = 0; k < 250; k++) {
        const hsize_t st[2] = {k + 500, 0}, ct[2] = {1, NX};
        part(d, H5T_NATIVE_DOUBLE, 2, st, ct, NULL, p, 0);
        p += NX;
    }
    for (k = 0; k < 100; k++) {
        const hsize_t st[2] = {0, 1000 + k}, ct[2] = {NY, 1};
        part(d, H5T_NATIVE_DOUBLE, 2, st, ct, NULL, p, 0);
        p += NY;
    }
    OK(H5Dclose(d));
    OK(H5Fclose(f));
}
static void zipslab_c(void) {
    const double* p = (const double*)g_out;
    size_t k, i;
    SAME(p, g_field + 500 * NX, 250 * NX * 8);
    p += 250 * NX;
    for (k = 0; k < 100; k++) {
        for (i = 0; i < NY; i++) {
            SAME(p, g_field + i * NX + 1000 + k, 8);
            p++;
        }
    }
}

/* a dataset that grows by one row at a time */
static void append_(int level) {
    hid_t f = create(), p = layout(100, 1000, level > 0, level, 0), s, d;
    hsize_t dim[2] = {0, 1000}, top[2] = {H5S_UNLIMITED, 1000}, k;
    s = H5Screate_simple(2, dim, top);
    d = H5Dcreate2(f, "x", H5T_IEEE_F64LE, s, H5P_DEFAULT, p, H5P_DEFAULT);
    OK(d);
    for (k = 0; k < 10000; k++) {
        const hsize_t st[2] = {k, 0}, ct[2] = {1, 1000};
        dim[0] = k + 1;
        OK(H5Dset_extent(d, dim));
        part(d, H5T_NATIVE_DOUBLE, 2, st, ct, NULL, g_field + 1000 * k, 1);
    }
    OK(H5Dclose(d));
    OK(H5Sclose(s));
    OK(H5Pclose(p));
    OK(H5Fclose(f));
}
static void append_w(void) {
    append_(0);
}
static void appendzip_w(void) {
    append_(4);
}
static void append_c(void) {
    SAME(g_out, g_field, 10000 * 1000 * 8);
}

enum { MANY = 10000 };
static void many_w(void) {
    hid_t f = create();
    hsize_t n = 100;
    char name[32];
    int k;
    for (k = 0; k < MANY; k++) {
        sprintf(name, "d%05d", k);
        put(f, name, H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, 1, &n, H5P_DEFAULT, g_noise + 100 * k);
    }
    OK(H5Fclose(f));
}
static void many_r(void) {
    hid_t f = open_();
    char name[32];
    int k;
    for (k = 0; k < MANY; k++) {
        sprintf(name, "d%05d", k);
        get(f, name, H5T_NATIVE_DOUBLE, (double*)g_out + 100 * k);
    }
    OK(H5Fclose(f));
}
static void many_c(void) {
    SAME(g_out, g_noise, MANY * 800);
}
static void scalar_w(void) {
    hid_t f = create();
    char name[32];
    int k;
    for (k = 0; k < MANY; k++) {
        sprintf(name, "s%05d", k);
        put(f, name, H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, 0, NULL, H5P_DEFAULT, g_noise + k);
    }
    OK(H5Fclose(f));
}
static void scalar_r(void) {
    hid_t f = open_();
    char name[32];
    int k;
    for (k = 0; k < MANY; k++) {
        sprintf(name, "s%05d", k);
        get(f, name, H5T_NATIVE_DOUBLE, (double*)g_out + k);
    }
    OK(H5Fclose(f));
}
static void scalar_c(void) {
    SAME(g_out, g_noise, MANY * 8);
}

/* groups four deep, each with one small dataset and an attribute */
static void tree_w(void) {
    hid_t f = create(), l = H5Pcreate(H5P_LINK_CREATE), s = H5Screate(H5S_SCALAR);
    char name[64];
    int k;
    hsize_t n = 10;
    OK(H5Pset_create_intermediate_group(l, 1));
    for (k = 0; k < 4096; k++) {
        hid_t g, a;
        sprintf(name, "a%d/b%d/c%d/d%d", k & 7, k >> 3 & 7, k >> 6 & 7, k >> 9);
        g = H5Gcreate2(f, name, l, H5P_DEFAULT, H5P_DEFAULT);
        OK(g);
        put(g, "x", H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, 1, &n, H5P_DEFAULT, g_noise + 10 * k);
        a = H5Acreate2(g, "number", H5T_STD_I32LE, s, H5P_DEFAULT, H5P_DEFAULT);
        OK(H5Awrite(a, H5T_NATIVE_INT, &k));
        OK(H5Aclose(a));
        OK(H5Gclose(g));
    }
    OK(H5Sclose(s));
    OK(H5Pclose(l));
    OK(H5Fclose(f));
}
static void tree_r(void) {
    hid_t f = open_();
    char name[64];
    int k;
    for (k = 0; k < 4096; k++) {
        hid_t g, a;
        sprintf(name, "a%d/b%d/c%d/d%d", k & 7, k >> 3 & 7, k >> 6 & 7, k >> 9);
        g = H5Gopen2(f, name, H5P_DEFAULT);
        OK(g);
        get(g, "x", H5T_NATIVE_DOUBLE, (double*)g_out + 10 * k);
        a = H5Aopen(g, "number", H5P_DEFAULT);
        OK(H5Aread(a, H5T_NATIVE_INT, (int*)((double*)g_out + 40960) + k));
        OK(H5Aclose(a));
        OK(H5Gclose(g));
    }
    OK(H5Fclose(f));
}
static void tree_c(void) {
    const int* a = (const int*)((double*)g_out + 40960);
    int k;
    SAME(g_out, g_noise, 40960 * 8);
    for (k = 0; k < 4096; k++) {
        SAME(a + k, &k, 4);
    }
}

enum { ATTRS = 1000 };
static void attr_w(void) {
    hid_t f = create(), s = H5Screate(H5S_SCALAR), g = H5Gcreate2(f, "g", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    char name[32];
    int k;
    for (k = 0; k < ATTRS; k++) {
        hid_t a;
        sprintf(name, "a%04d", k);
        a = H5Acreate2(g, name, H5T_IEEE_F64LE, s, H5P_DEFAULT, H5P_DEFAULT);
        OK(a);
        OK(H5Awrite(a, H5T_NATIVE_DOUBLE, g_noise + k));
        OK(H5Aclose(a));
    }
    OK(H5Gclose(g));
    OK(H5Sclose(s));
    OK(H5Fclose(f));
}
static void attr_r(void) {
    hid_t f = open_(), g = H5Gopen2(f, "g", H5P_DEFAULT);
    char name[32];
    int k;
    for (k = 0; k < ATTRS; k++) {
        hid_t a;
        sprintf(name, "a%04d", k);
        a = H5Aopen(g, name, H5P_DEFAULT);
        OK(a);
        OK(H5Aread(a, H5T_NATIVE_DOUBLE, (double*)g_out + k));
        OK(H5Aclose(a));
    }
    OK(H5Gclose(g));
    OK(H5Fclose(f));
}
static void attr_c(void) {
    SAME(g_out, g_noise, ATTRS * 8);
}

enum { TEXTS = 200000 };
static char (*g_text)[40];
static char** g_textp;
static void texts(void) {
    int k;
    if (g_text) {
        return;
    }
    g_text = (char(*)[40])calloc(TEXTS, 40);
    g_textp = (char**)malloc(TEXTS * sizeof(char*));
    for (k = 0; k < TEXTS; k++) {
        sprintf(g_text[k], k % 3 ? "entry %d of the list" : "item %d", k);
        g_textp[k] = g_text[k];
    }
}
static hid_t vltype(void) {
    hid_t t = H5Tcopy(H5T_C_S1);
    OK(H5Tset_size(t, H5T_VARIABLE));
    OK(H5Tset_cset(t, H5T_CSET_UTF8));
    return t;
}
static void text_w(void) {
    hid_t f, t;
    hsize_t n = TEXTS;
    texts();
    f = create();
    t = vltype();
    put(f, "x", t, t, 1, &n, H5P_DEFAULT, g_textp);
    OK(H5Tclose(t));
    OK(H5Fclose(f));
}
static void text_r(void) {
    hid_t f = open_(), t = vltype();
    get(f, "x", t, g_out);
    OK(H5Tclose(t));
    OK(H5Fclose(f));
}
static void text_c(void) {
    char** p = (char**)g_out;
    hsize_t n = TEXTS;
    hid_t t = vltype(), s = H5Screate_simple(1, &n, NULL);
    int k;
    for (k = 0; k < TEXTS; k++) {
        SAME(p[k], g_text[k], strlen(g_text[k]) + 1);
    }
    OK(H5Dvlen_reclaim(t, s, H5P_DEFAULT, g_out));
    OK(H5Sclose(s));
    OK(H5Tclose(t));
}

typedef struct {
    double time, value;
    int id;
    float weight;
} Rec;
enum { RECS = 2000000 };
static Rec* g_rec;
static hid_t rectype(void) {
    hid_t t = H5Tcreate(H5T_COMPOUND, sizeof(Rec));
    OK(H5Tinsert(t, "time", HOFFSET(Rec, time), H5T_NATIVE_DOUBLE));
    OK(H5Tinsert(t, "value", HOFFSET(Rec, value), H5T_NATIVE_DOUBLE));
    OK(H5Tinsert(t, "id", HOFFSET(Rec, id), H5T_NATIVE_INT));
    OK(H5Tinsert(t, "weight", HOFFSET(Rec, weight), H5T_NATIVE_FLOAT));
    return t;
}
static void record_w(void) {
    hid_t f, t;
    hsize_t n = RECS, k;
    if (!g_rec) {
        g_rec = (Rec*)malloc(RECS * sizeof(Rec));
        for (k = 0; k < RECS; k++) {
            g_rec[k].time = 0.001 * (double)k;
            g_rec[k].value = g_field[k];
            g_rec[k].id = g_count[k];
            g_rec[k].weight = (float)g_field[2 * k];
        }
    }
    f = create();
    t = rectype();
    put(f, "x", t, t, 1, &n, H5P_DEFAULT, g_rec);
    OK(H5Tclose(t));
    OK(H5Fclose(f));
}
static void record_r(void) {
    hid_t f = open_(), t = rectype();
    get(f, "x", t, g_out);
    OK(H5Tclose(t));
    OK(H5Fclose(f));
}
static void record_c(void) {
    SAME(g_out, g_rec, RECS * sizeof(Rec));
}
static void member_r(void) {
    hid_t f = open_(), t = H5Tcreate(H5T_COMPOUND, 8);
    OK(H5Tinsert(t, "value", 0, H5T_NATIVE_DOUBLE));
    get(f, "x", t, g_out);
    OK(H5Tclose(t));
    OK(H5Fclose(f));
}
static void member_c(void) {
    size_t k;
    for (k = 0; k < RECS; k++) {
        SAME((double*)g_out + k, &g_rec[k].value, 8);
    }
}

/* another type in the file than in memory */
static void convert_w(void) {
    hid_t f = create();
    put(f, "x", H5T_STD_I16LE, H5T_NATIVE_INT, 2, g_dim, H5P_DEFAULT, g_count);
    OK(H5Fclose(f));
}
static void convert_r(void) {
    hid_t f = open_();
    get(f, "x", H5T_NATIVE_DOUBLE, g_out);
    OK(H5Fclose(f));
}
static void convert_c(void) {
    size_t k;
    for (k = 0; k < NN; k++) {
        const double v = g_count[k];
        SAME((double*)g_out + k, &v, 8);
    }
}
static void swap_w(void) {
    hid_t f = create();
    put(f, "x", H5T_IEEE_F64BE, H5T_NATIVE_DOUBLE, 2, g_dim, H5P_DEFAULT, g_noise);
    OK(H5Fclose(f));
}

/* open and close, with one small value read */
static void open_w(void) {
    int k;
    for (k = 0; k < 1000; k++) {
        hid_t f = create();
        put(f, "v", H5T_IEEE_F64LE, H5T_NATIVE_DOUBLE, 0, NULL, H5P_DEFAULT, g_noise + k);
        OK(H5Fclose(f));
    }
}
static void open_r(void) {
    int k;
    for (k = 0; k < 1000; k++) {
        hid_t f = open_();
        get(f, "v", H5T_NATIVE_DOUBLE, (double*)g_out + k);
        OK(H5Fclose(f));
    }
}
static void open_c(void) {
    SAME(g_out, g_noise + 999, 8);
}

static const struct {
    const char* name;
    void (*write)(void), (*read)(void), (*check)(void);
} g_case[] = {
    {"contiguous", contig_w, contig_r, contig_c},
    {"slabs", NULL, slab_r, slab_c},
    {"single-values", NULL, points_r, points_c},
    {"chunked", chunk_w, contig_r, contig_c},
    {"chunked-checksum", chunksum_w, contig_r, contig_c},
    {"gzip", gzip_w, contig_r, zip_c},
    {"shuffle-gzip", shufzip_w, contig_r, zip_c},
    {"gzip-rows-columns", NULL, zipslab_r, zipslab_c},
    {"integers-gzip", intzip_w, intzip_r, intzip_c},
    {"append-rows", append_w, contig_r, append_c},
    {"append-rows-gzip", appendzip_w, contig_r, append_c},
    {"small-datasets", many_w, many_r, many_c},
    {"scalars", scalar_w, scalar_r, scalar_c},
    {"groups", tree_w, tree_r, tree_c},
    {"attributes", attr_w, attr_r, attr_c},
    {"texts", text_w, text_r, text_c},
    {"records", record_w, record_r, record_c},
    {"one-member", NULL, member_r, member_c},
    {"int16-to-double", convert_w, convert_r, convert_c},
    {"big-endian", swap_w, contig_r, contig_c},
    {"open-close", open_w, open_r, open_c},
};

int main(int argc, char** argv) {
    const int reps = argc > 3 ? atoi(argv[3]) : 3;
    size_t c;
    if (argc < 4) {
        fprintf(stderr, "usage: bench_hdf5 FOLDER EXTENSION REPEATS [CASE...]\n");
        return 2;
    }
#if defined(BENCH_THREADS) && !defined(USE_HDF5)
    nh5_set_threads(BENCH_THREADS);
#endif
    setvbuf(stdout, NULL, _IOLBF, 1 << 14);
    prepare();
    sprintf(g_path, "%.900s/bench.%.20s", argv[1], argv[2]);
    for (c = 0; c < sizeof g_case / sizeof *g_case; c++) {
        double w = 0, r = 0, t;
        struct stat st;
        int k, want = argc < 5;
        for (k = 4; k < argc; k++) {
            want |= !strcmp(argv[k], g_case[c].name);
        }
        if (!want && !(g_case[c].write == NULL && argc > 4)) {
            int later = 0;      /* the file is needed by a case after this one */
            for (k = 4; k < argc && g_case[c].write; k++) {
                size_t j;
                for (j = c + 1; j < sizeof g_case / sizeof *g_case && !g_case[j].write; j++) {
                    later |= !strcmp(argv[k], g_case[j].name);
                }
            }
            if (later) {
                g_case[c].write();
            }
            continue;
        }
        if (!want) {
            continue;
        }
        for (k = 0; k < reps && g_case[c].write; k++) {
            remove(g_path);
            t = now();
            g_case[c].write();
            t = now() - t;
            w = !k || t < w ? t : w;
        }
        for (k = 0; k < reps; k++) {
            t = now();
            g_case[c].read();
            t = now() - t;
            r = !k || t < r ? t : r;
            g_case[c].check();
        }
        stat(g_path, &st);
        printf("%-20s %10.2f %10.2f %12.0f\n", g_case[c].name, w, r, (double)st.st_size);
    }
    remove(g_path);
    return 0;
}
