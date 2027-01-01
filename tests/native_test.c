/*
 * The native C API (neoh5.h): what every call returns, its errors, and
 * the bundled compression functions. Writes native.h5 and parallel.h5 into the current
 * directory, which run_tests.py compares with h5py.
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "neoh5.h"
#include "neoh5_hdf5.h"
#include "../src/zmat/zmatlib.h"

static int failures = 0, checks = 0;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAILED (line %d): %s [%s]\n", __LINE__, #x, nh5_errmsg()); } } while (0)
/* a call that must be refused, with a message */
#define BAD(x) CHECK((x) < 0 && *nh5_errmsg())
#define ALL NULL, NULL, NULL

static void types(nh5_t f) {
    nh5_typeinfo ti;
    char name[32];
    size_t off;
    nh5_t t, u, b;
    const uint64_t d[2] = {2, 3};
    const int16_t one = 1, two = 2;

    for (int n = 1; n <= 8; n *= 2) {
        t = nh5_type_int(n, n & 5);
        CHECK(nh5_type_info(t, &ti) == 0 && ti.cls == NH5_INT && ti.size == (size_t)n && ti.is_signed == ((n & 5) != 0));
        CHECK(nh5_close(t) == 0);
    }
    BAD(nh5_type_int(3, 1));
    for (int n = 2; n <= 8; n *= 2) {
        t = nh5_type_float(n);
        CHECK(nh5_type_info(t, &ti) == 0 && ti.cls == NH5_FLOAT && ti.size == (size_t)n);
        nh5_close(t);
    }
    t = nh5_type_float(sizeof(long double));
    CHECK(nh5_type_equal(t, sizeof(long double) > 8 ? NH5_LDBL : NH5_F64) == 1);
    nh5_close(t);
    BAD(nh5_type_float(5));
    t = nh5_type_string(7, 1);
    CHECK(nh5_type_info(t, &ti) == 0 && ti.cls == NH5_STRING && ti.size == 7 && ti.utf8 && !ti.is_vlen_str && ti.strpad == 1);
    BAD(nh5_type_base(t));
    nh5_close(t);
    t = nh5_type_string(0, 1);
    CHECK(nh5_type_info(t, &ti) == 0 && ti.is_vlen_str && nh5_type_equal(t, NH5_STR) == 1);
    nh5_close(t);

    t = nh5_type_record(12);
    CHECK(nh5_type_add_field(t, "a", 0, NH5_I32) == 0 && nh5_type_add_field(t, "b", 4, NH5_F64) == 0);
    BAD(nh5_type_add_field(t, "c", 8, NH5_F64));
    BAD(nh5_type_add_field(NH5_I32, "c", 0, NH5_I8));
    CHECK(nh5_type_info(t, &ti) == 0 && ti.cls == NH5_RECORD && ti.nfields == 2);
    CHECK(nh5_type_field(t, 1, name, sizeof(name), &off, &u) >= 0 && !strcmp(name, "b") && off == 4 && nh5_type_equal(u, NH5_F64) == 1);
    nh5_close(u);
    BAD(nh5_type_field(t, 2, name, sizeof(name), &off, NULL));
    u = nh5_type_native(t);
    CHECK(nh5_type_info(u, &ti) == 0 && ti.size == 16 && nh5_type_equal(t, u) == 0);
    nh5_close(u);
    nh5_close(t);

    t = nh5_type_array(NH5_I16, 2, d);
    CHECK(nh5_type_info(t, &ti) == 0 && ti.cls == NH5_ARRAY && ti.size == 12 && ti.rank == 2 && ti.dims[1] == 3);
    b = nh5_type_base(t);
    CHECK(nh5_type_equal(b, NH5_I16) == 1);
    nh5_close(b);
    nh5_close(t);
    t = nh5_type_complex(NH5_F32);
    CHECK(nh5_type_info(t, &ti) == 0 && ti.cls == NH5_COMPLEX && ti.size == 8);
    nh5_close(t);
    BAD(nh5_type_complex(NH5_I32));
    t = nh5_type_list(NH5_F32);
    CHECK(nh5_type_info(t, &ti) == 0 && ti.cls == NH5_LIST && ti.size == sizeof(size_t) + sizeof(void*));
    nh5_close(t);

    t = nh5_type_enum(NH5_I16);
    CHECK(nh5_type_add_enum(t, "one", &one) == 0 && nh5_type_add_enum(t, "two", &two) == 0);
    BAD(nh5_type_add_enum(NH5_I16, "x", &one));
    BAD(nh5_type_enum(NH5_F32));
    CHECK(nh5_type_info(t, &ti) == 0 && ti.cls == NH5_ENUM && ti.nfields == 2 && ti.size == 2);
    CHECK(nh5_type_field(t, 1, name, sizeof(name), NULL, NULL) >= 0 && !strcmp(name, "two"));
    {
        const int16_t v[3] = {2, 1, 2};
        const uint64_t n = 3;
        nh5_t x = nh5_create(f, "choices", t, 1, &n, NULL, NULL);
        CHECK(x > 0 && nh5_write(x, t, ALL, v) == 0 && nh5_close(x) == 0);
    }
    nh5_close(t);

    BAD(nh5_type_list(777));
    BAD(nh5_type_enum(777));
    BAD(nh5_type_complex(777));
    BAD(nh5_type_native(777));
    BAD(nh5_type_info(777, &ti));
    BAD(nh5_type_equal(777, NH5_I8));
    BAD(nh5_type_array(777, 2, d));
    BAD(nh5_type_add_field(777, "a", 0, NH5_I8));
    BAD(nh5_type_add_enum(777, "a", &one));
    BAD(nh5_type_field(777, 0, name, 1, NULL, NULL));
    BAD(nh5_type_base(777));
    BAD(nh5_type_info(f, &ti));
    CHECK(nh5_close(NH5_I32) == 0);             /* predefined types stay */
    CHECK(nh5_type_info(NH5_I32, &ti) == 0);
}

static void tree(nh5_t f) {
    char name[8];
    int kind;
    nh5_t g, h, x;

    CHECK(nh5_kind(f) == NH5_FILE && nh5_kind(777) == NH5_BAD && nh5_kind(NH5_I8) == NH5_TYPE);
    g = nh5_mkgroup(f, "a/b/c");
    CHECK(g > 0 && nh5_kind(g) == NH5_GROUP && nh5_exists(f, "a/b/c") == 1 && nh5_exists(f, "a/x") == 0);
    h = nh5_mkgroup(g, "/a/d");
    CHECK(h > 0);
    CHECK(nh5_softlink(g, "up", "/a") == 0 && nh5_extlink(g, "out", "nowhere.h5", "/x") == 0);
    CHECK(nh5_hardlink(h, "again", g) == 0 && nh5_exists(f, "/a/d/again/up") == 1);
    BAD(nh5_hardlink(h, "again", g));
    CHECK(nh5_nchildren(g) == 2);
    CHECK(nh5_child(g, 0, name, sizeof(name), &kind) == 3 && !strcmp(name, "out") && kind == -3);
    CHECK(nh5_child(g, 1, name, sizeof(name), &kind) == 2 && kind == -2);
    CHECK(nh5_child(h, 0, name, 3, &kind) == 5 && !strcmp(name, "ag") && kind == NH5_GROUP);    /* cut short */
    BAD(nh5_child(g, 2, name, sizeof(name), &kind));
    BAD(nh5_child(g, -1, name, sizeof(name), &kind));
    BAD(nh5_unlink(g, "nothing"));
    BAD(nh5_get(g, "nothing"));
    BAD(nh5_get(g, "out"));                     /* the file is not there */
    BAD(nh5_mkgroup(f, ""));
    CHECK(nh5_softlink(f, "gone", "/not/there") == 0 && nh5_exists(f, "gone") >= 0);
    BAD(nh5_get(f, "gone"));
    CHECK(nh5_softlink(f, "loop1", "loop2") == 0 && nh5_softlink(f, "loop2", "loop1") == 0);
    BAD(nh5_get(f, "loop1"));
    CHECK(nh5_unlink(f, "loop1") == 0 && nh5_unlink(f, "loop2") == 0 && nh5_unlink(f, "gone") == 0);
    x = nh5_get(f, "a/./b//c/");
    CHECK(x > 0 && nh5_close(x) == 0);
    x = nh5_get(g, ".");
    CHECK(x > 0 && nh5_close(x) == 0);
    nh5_close(h);
    nh5_close(g);
    BAD(nh5_close(g));                          /* closed already */

    BAD(nh5_flush(777));
    BAD(nh5_get(777, "a"));
    BAD(nh5_mkgroup(777, "a"));
    BAD(nh5_nchildren(777));
    BAD(nh5_child(777, 0, name, sizeof(name), &kind));
    BAD(nh5_unlink(777, "a"));
    BAD(nh5_softlink(777, "a", "b"));
    BAD(nh5_extlink(777, "a", "b", "c"));
    BAD(nh5_hardlink(777, "a", f));
    BAD(nh5_hardlink(f, "a2", 777));
    BAD(nh5_get(NH5_I8, "a"));
    CHECK(nh5_exists(777, "a") <= 0);
}

static void data(nh5_t f) {
    const uint64_t d[2] = {6, 5}, c[2] = {2, 5}, big[2] = {UINT64_MAX, 5}, grown[2] = {8, 5}, n1 = 1;
    const uint64_t s0[2] = {1, 1}, k0[2] = {2, 2}, st[2] = {2, 3}, zero[2] = {0, 0}, far[2] = {7, 0};
    const uint64_t wrap[2] = {UINT64_MAX, 0}, k3[2] = {2, 3};
    uint64_t dims[32], maxd[32];
    int v[40], r[40], box[4];
    const int fill = -7;
    nh5_create_opts o;
    nh5_t x, a, g, t;

    for (int i = 0; i < 40; i++) {
        v[i] = i * i - 50;
    }
    memset(&o, 0, sizeof(o));
    o.layout = 2;
    o.chunk = c;
    o.deflate = 5;
    o.shuffle = o.fletcher32 = 1;
    o.fill = &fill;
    x = nh5_create(f, "grid", NH5_I32, 2, d, big, &o);
    CHECK(x > 0 && nh5_shape(x, dims, maxd) == 2 && dims[0] == 6 && maxd[0] == UINT64_MAX && maxd[1] == 5);
    CHECK(nh5_layout(x, dims) == 2 && dims[0] == 2 && dims[1] == 5 && nh5_layout(x, NULL) == 2);
    CHECK(nh5_storage_size(x) == 0);
    CHECK(nh5_write(x, NH5_I32, ALL, v) == 0 && nh5_storage_size(x) > 0);
    CHECK(nh5_resize(x, grown) == 0 && nh5_read(x, NH5_I32, ALL, r) == 0 && !memcmp(r, v, 30 * sizeof(int)) && r[39] == -7);
    CHECK(nh5_read(x, NH5_I32, s0, k0, st, box) == 0 && box[0] == v[6] && box[1] == v[9] && box[2] == v[16] && box[3] == v[19]);
    CHECK(nh5_read(x, NH5_I32, far, NULL, NULL, r) == 0 && r[4] == -7);
    BAD(nh5_read(x, NH5_I32, NULL, grown, st, r));
    BAD(nh5_read(x, NH5_I32, s0, k0, zero, r));
    BAD(nh5_read(x, NH5_I32, wrap, k0, NULL, r));
    BAD(nh5_read(x, NH5_I32, wrap, NULL, NULL, r));
    BAD(nh5_read(x, NH5_I32, st, k3, wrap, r));
    BAD(nh5_create(f, "grid", NH5_I32, 2, d, NULL, NULL));
    BAD(nh5_create(f, "", NH5_I32, 2, d, NULL, NULL));
    BAD(nh5_create(f, "grid/inside", NH5_I32, 2, d, NULL, NULL));

    CHECK(nh5_attr_write(x, "unit", NH5_F64, 0, NULL, &(double) {
        2.5
    }) == 0);
    CHECK(nh5_attr_write(x, "list", NH5_I32, 1, c, v) == 0 && nh5_nattrs(x) == 2);
    CHECK(nh5_attr_name(x, 1, (char*)r, 40) == 4 && !strcmp((char*)r, "list"));
    BAD(nh5_attr_name(x, 2, (char*)r, 40));
    BAD(nh5_attr(x, "none"));
    BAD(nh5_attr_delete(x, "none"));
    a = nh5_attr(x, "list");
    CHECK(a > 0 && nh5_shape(a, dims, maxd) == 1 && dims[0] == 2 && maxd[0] == 2);
    CHECK(nh5_read(a, NH5_I32, ALL, r) == 0 && r[0] == -50 && r[1] == -49);
    t = nh5_type_of(a);
    CHECK(nh5_type_equal(t, NH5_I32) == 1);
    nh5_close(t);
    BAD(nh5_layout(a, NULL));
    BAD(nh5_storage_size(a));
    BAD(nh5_resize(a, grown));
    BAD(nh5_write(a, NH5_I32, ALL, v));
    CHECK(nh5_attr_delete(x, "list") == 0);
    BAD(nh5_read(a, NH5_I32, ALL, r));          /* it is gone */
    BAD(nh5_type_of(a));
    nh5_close(a);
    nh5_close(x);

    g = nh5_get(f, "a");
    BAD(nh5_read(g, NH5_I32, ALL, r));
    BAD(nh5_type_of(g));
    BAD(nh5_shape(g, dims, NULL));
    BAD(nh5_nattrs(777));
    BAD(nh5_attr_name(777, 0, (char*)r, 40));
    BAD(nh5_attr(777, "a"));
    BAD(nh5_attr_write(777, "a", NH5_I32, 1, &n1, v));
    BAD(nh5_attr_delete(777, "a"));
    BAD(nh5_create(777, "x", NH5_I32, 1, &n1, NULL, NULL));
    BAD(nh5_create(f, "x", 777, 1, &n1, NULL, NULL));
    BAD(nh5_create(f, "x", NH5_I32, 33, d, NULL, NULL));
    BAD(nh5_read(777, NH5_I32, ALL, r));
    BAD(nh5_write(777, NH5_I32, ALL, r));
    BAD(nh5_resize(777, d));
    BAD(nh5_reclaim(777, r, 1));
    nh5_close(g);

    /* strings that the caller frees, and a null dataset */
    {
        const char* s[2] = {"alpha", "be\xce\xb2ta"};
        char* q[2] = {NULL, NULL};
        x = nh5_create(f, "words", NH5_STR, 1, c, NULL, NULL);
        CHECK(nh5_write(x, NH5_STR, ALL, s) == 0 && nh5_read(x, NH5_STR, ALL, q) == 0 && !strcmp(q[1], s[1]));
        nh5_free(q[0]);
        q[0] = NULL;
        CHECK(nh5_reclaim(NH5_STR, q, 2) == 0);
        nh5_close(x);
    }
    x = nh5_create(f, "empty", NH5_I32, -2, NULL, NULL, NULL);
    CHECK(x > 0 && nh5_shape(x, dims, NULL) == -2);
    nh5_close(x);
    BAD(nh5_create(f, "empty2", NH5_I32, -1, NULL, NULL, NULL));
}

static void virtuals(nh5_t f) {
    const uint64_t d[2] = {6, 5}, half[2] = {3, 5}, at[2] = {3, 0}, zero[2] = {0, 0};
    const int fill = 9;
    int r[30];
    nh5_vsource s[2];
    nh5_t x;

    memset(s, 0, sizeof(s));
    s[0].dataset = s[1].dataset = "/grid";
    s[0].src_rank = s[1].src_rank = 2;
    s[0].src_dims = s[1].src_dims = (const uint64_t[2]) {
        8, 5
    };
    s[0].count = s[0].src_count = half;
    s[0].src_start = at;
    x = nh5_create_virtual(f, "view", NH5_I32, 2, d, NULL, &fill, 1, s);
    CHECK(x > 0 && nh5_layout(x, NULL) == 3 && nh5_read(x, NH5_I32, ALL, r) == 0 && r[0] == 15 * 15 - 50 && r[29] == 9);
    nh5_close(x);
    BAD(nh5_create_virtual(f, "view", NH5_I32, 2, d, NULL, &fill, 1, s));
    s[0].stride = zero;
    BAD(nh5_create_virtual(f, "view2", NH5_I32, 2, d, NULL, &fill, 1, s));
    BAD(nh5_create_virtual(777, "view2", NH5_I32, 2, d, NULL, &fill, 1, s));
}

/* a filter of the user, in a dataset made with the HDF5-compatible API and used with both */
static size_t flip(unsigned flags, size_t ncd, const unsigned* cd, size_t nbytes, size_t* bufsize, void** buf) {
    unsigned char* p = (unsigned char*)*buf;
    (void)flags;
    (void)bufsize;
    for (size_t i = 0; i < nbytes; i++) {
        p[i] ^= (unsigned char)(ncd ? cd[0] : 0);
    }
    return nbytes;
}
static size_t broken(unsigned flags, size_t ncd, const unsigned* cd, size_t nbytes, size_t* bufsize, void** buf) {
    (void)flags, (void)ncd, (void)cd, (void)nbytes, (void)bufsize, (void)buf;
    return 0;
}

static void filters(nh5_t f) {
    const hsize_t n = 6, c = 3;
    const unsigned key = 0x5a;
    const float v[6] = {1, 2, 3, 4, 5, 6};
    float r[6];
    hid_t p = H5Pcreate(H5P_DATASET_CREATE), s = H5Screate_simple(1, &n, NULL), x, t;

    H5Eset_auto2(H5E_DEFAULT, NULL, NULL);
    CHECK(H5Pset_chunk(p, 1, &c) == 0 && H5Pset_filter(p, 300, 0, 1, &key) == 0);
    CHECK(nh5_register_filter(300, "flip", flip) == 0 && H5Zfilter_avail(300) == 1);
    x = H5Dcreate2(f, "flipped", H5T_NATIVE_FLOAT, s, H5P_DEFAULT, p, H5P_DEFAULT);
    CHECK(x > 0 && nh5_write(x, NH5_F32, ALL, v) == 0 && nh5_read(x, NH5_F32, ALL, r) == 0 && !memcmp(v, r, sizeof(v)));
    CHECK(nh5_register_filter(300, "flip", broken) == 0);
    H5Dclose(x);
    x = nh5_get(f, "flipped");
    BAD(nh5_read(x, NH5_F32, ALL, r));
    CHECK(strlen(neoh5_H5Elast()) > 0);
    BAD(H5Dwrite(x, H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT, v) < 0 || H5Fflush(f, H5F_SCOPE_LOCAL) < 0 ? -1 : 0);
    CHECK(nh5_register_filter(300, "flip", flip) == 0);
    CHECK(H5Dwrite(x, H5T_NATIVE_FLOAT, H5S_ALL, H5S_ALL, H5P_DEFAULT, v) == 0);
    H5Dclose(x);
    H5Pclose(p);
    t = H5Tcomplex_create(H5T_NATIVE_DOUBLE);
    CHECK(t > 0 && H5Tget_size(t) == 16);
    H5Tclose(t);
    {
        const char* w[6] = {"a", "b", "c", "d", "e", "f"};
        char* q[6];
        x = H5Dcreate2(f, "letters", NH5_STR, s, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
        CHECK(nh5_write(x, NH5_STR, ALL, w) == 0 && nh5_read(x, NH5_STR, ALL, q) == 0 && !strcmp(q[5], "f"));
        CHECK(H5Treclaim(NH5_STR, s, H5P_DEFAULT, q) == 0);
        H5Dclose(x);
    }
    H5Sclose(s);
}

/* datatypes as they are stored, in forms that other programs wrote or nobody should */
static hid_t decoded(const char* bytes, size_t n) {
    char b[600];
    memset(b, 0, sizeof(b));
    b[1] = 1;
    memcpy(b + 2, bytes, n);
    return H5Tdecode(b);
}
#define DECODE(s) decoded(s, sizeof(s) - 1)
#define INT32 "\x10\x08\0\0\4\0\0\0\0\0\x20\0"

static void stored_types(nh5_t f) {
    char enc[200];
    size_t n = sizeof(enc);
    hsize_t d[2];
    hid_t t = DECODE(INT32), u, s;
    CHECK(t > 0 && H5Tequal(t, H5T_STD_I32LE) == 1);
    H5Tclose(t);
    t = DECODE("\x14\1\0\0\2\0\0\0\0\0\x10\0");
    CHECK(t > 0 && H5Tequal(t, H5T_STD_B16BE) == 1);
    H5Tclose(t);
    /* a time, which goes into a file and comes back */
    t = DECODE("\x12\1\0\0\4\0\0\0\x20\0");
    CHECK(t > 0 && H5Tget_class(t) == H5T_TIME && H5Tencode(t, enc, &n) == 0);
    u = H5Tdecode(enc);
    CHECK(u > 0 && H5Tequal(t, u) == 1 && H5Tget_order(u) == H5T_ORDER_BE);
    H5Tclose(u);
    {
        const int v[2] = {12345, -6};
        int r[2] = {0, 0};
        const uint64_t two = 2;
        u = nh5_create(f, "when", t, 1, &two, NULL, NULL);
        CHECK(u > 0 && nh5_write(u, t, ALL, v) == 0 && nh5_read(u, t, ALL, r) == 0 && r[0] == v[0] && r[1] == v[1]);
        BAD(nh5_read(u, NH5_I32, ALL, r));
        nh5_close(u);
    }
    H5Tclose(t);
    /* a member of a version 1 record can be an array itself */
#define MEMBER(count, size, off, dims) "\x16" count "\0\0" size "\0\0\0" "arr\0\0\0\0\0" off "\0\0\0" "\2\0\0\0" "\0\0\0\0" "\0\0\0\0" dims "\0\0\0\0" "\0\0\0\0" INT32
    t = DECODE(MEMBER("\1", "\x20", "\4", "\2\0\0\0\3\0\0\0"));
    u = H5Tget_member_type(t, 0);
    CHECK(t > 0 && H5Tget_array_ndims(u) == 2 && H5Tget_array_dims2(u, d) == 2 && d[0] == 2 && d[1] == 3 && H5Tget_size(u) == 24);
    H5Tclose(u);
    H5Tclose(t);
    BAD(DECODE(MEMBER("\1", "\x20", "\x0c", "\2\0\0\0\3\0\0\0")));           /* ends after its record */
    BAD(DECODE(MEMBER("\1", "\x20", "\4", "\xff\xff\xff\xff\xff\xff\xff\xff")));
    BAD(DECODE("\x10\x08\0\0\0\0\0\0\0\0\x20\0"));                          /* no size */
    BAD(DECODE("\x10\x08\0\0\xff\xff\xff\xff\0\0\x20\0"));
    BAD(DECODE("\x11\x41\x1f\0\4\0\0\0\0\0\x20\0\x17\x08\0\x17\x7f\0\0\0"));  /* the byte order of VAX */
    BAD(DECODE("\x18\0\0\0\1\0\0\0" INT32));                                 /* an enumeration smaller than its base */
    BAD(DECODE("\x19\0\0\0\4\0\0\0" INT32));                                 /* a list without room for its address */
    BAD(DECODE("\x3a\0\0\0\4\0\0\0\1\3\0\0\0" INT32));                     /* an array larger than it says */
    BAD(DECODE("\x3a\0\0\0\4\0\0\0\2\xff\xff\xff\xff\xff\xff\xff\xff" INT32));
    BAD(DECODE("\x5b\0\0\0\x08\0\0\0" INT32));                                /* complex numbers */
    BAD(DECODE("\x5b\1\0\0\x08\0\0\0" INT32));
    BAD(DECODE("\x1f\0\0\0\4\0\0\0"));                                       /* no such class */

    /* text of a fixed size as strings of any length, and records as complex numbers */
    {
        const char v[3][5] = {{'a', 'b', 0, 0, 0}, {'f', 'i', 'v', 'e', 's'}, {0}};
        char* q[3];
        const uint64_t three = 3, two = 2;
        const float z[4] = {1, 2, 3, 4};
        double c[4];
        s = nh5_type_string(5, 0);
        u = nh5_create(f, "fixed", s, 1, &three, NULL, NULL);
        CHECK(nh5_write(u, s, ALL, v) == 0 && nh5_read(u, NH5_STR, ALL, q) == 0);
        CHECK(!strcmp(q[0], "ab") && !strcmp(q[1], "fives") && !strcmp(q[2], ""));
        nh5_reclaim(NH5_STR, q, 3);
        BAD(nh5_read(u, NH5_I32, ALL, c));
        nh5_close(u);
        nh5_close(s);
        s = nh5_type_record(8);
        nh5_type_add_field(s, "real", 0, NH5_F32);
        nh5_type_add_field(s, "imag", 4, NH5_F32);
        t = nh5_type_complex(NH5_F64);
        u = nh5_create(f, "pairs", s, 1, &two, NULL, NULL);
        CHECK(nh5_write(u, s, ALL, z) == 0 && nh5_read(u, t, ALL, c) == 0 && c[0] == 1 && c[3] == 4);
        nh5_close(u);
        u = nh5_create(f, "reals", NH5_F32, 1, &two, NULL, NULL);
        CHECK(nh5_write(u, NH5_F32, ALL, z) == 0 && nh5_read(u, t, ALL, c) == 0 && c[1] == 0 && c[2] == 2 && c[3] == 0);
        BAD(nh5_read(u, NH5_STR, ALL, c));
        nh5_close(u);
        nh5_close(t);
        nh5_close(s);
    }
}

static void files(void) {
    nh5_t f, g, x;
    const uint64_t n = 3;
    int v[3] = {1, 2, 3};
    FILE* fp;

    CHECK(strstr(nh5_version(), "NeoH5") == nh5_version());
    fp = fopen("text.txt", "w");
    fputs("not an HDF5 file, but longer than a signature", fp);
    fclose(fp);
    CHECK(nh5_is_hdf5("text.txt") == 0 && nh5_is_hdf5("missing.h5") <= 0 && nh5_is_hdf5("native.h5") == 1);
    BAD(nh5_open("text.txt", "r"));
    BAD(nh5_open("missing.h5", "r"));
    BAD(nh5_open("no/such/folder/x.h5", "w"));
    BAD(nh5_open("native.h5", "x"));
    BAD(nh5_open("native.h5", "?"));
    f = nh5_open("native.h5", "r");
    CHECK(f > 0);
    BAD(nh5_open("native.h5", "r+"));           /* open read-only */
    BAD(nh5_open("native.h5", "w"));
    BAD(nh5_mkgroup(f, "new"));
    BAD(nh5_attr_write(f, "a", NH5_I32, 1, &n, v));
    BAD(nh5_attr_delete(f, "a"));
    BAD(nh5_create(f, "new", NH5_I32, 1, &n, NULL, NULL));
    BAD(nh5_unlink(f, "a"));
    x = nh5_get(f, "grid");
    BAD(nh5_write(x, NH5_I32, ALL, v));
    nh5_close(x);
    g = nh5_open("other.h5", "x");
    CHECK(g > 0);
    BAD(nh5_hardlink(g, "a", f));
    CHECK(nh5_close(g) == 0 && nh5_close(f) == 0);
}

/* chunks of 8 MB and more are compressed by several threads */
static void parallel(void) {
    const uint64_t n = 5000000;
    uint64_t c;
    int* v = (int*)malloc(n * sizeof(int)), *r = (int*)malloc(n * sizeof(int));
    nh5_create_opts o;
    nh5_t f, x;

    for (uint64_t i = 0; i < n; i++) {
        v[i] = (int)((i * i) % 1000003);
    }
    memset(&o, 0, sizeof(o));
    o.layout = 2;
    o.chunk = &c;
    f = nh5_open("parallel.h5", "w");
    for (int level = 0; level <= 9; level += 3) {
        char name[16];
        snprintf(name, sizeof(name), "level%d", level);
        o.deflate = level;
        c = level == 6 ? n : n / 2;             /* one chunk: threads inside it; two: one each */
        o.shuffle = level == 6;
        nh5_set_threads(level == 9 ? 1 : 4);
        x = nh5_create(f, name, NH5_I32, 1, &n, NULL, &o);
        CHECK(x > 0 && nh5_write(x, NH5_I32, ALL, v) == 0);
        memset(r, 0, n * sizeof(int));
        CHECK(nh5_read(x, NH5_I32, ALL, r) == 0 && !memcmp(v, r, n * sizeof(int)));
        CHECK(level == 0 || nh5_storage_size(x) < (int64_t)(n * 4));
        nh5_close(x);
    }
    nh5_set_threads(0);
    nh5_close(f);
    free(v);
    free(r);
}

/* one compression and back; the size of the compressed data */
static size_t around(const unsigned char* in, size_t n, int id, int how) {
    unsigned char* z = NULL, *out = NULL;
    size_t nz = 0, nout = 0;
    int ret = 0;

    CHECK(zmat_run(n, (unsigned char*)in, &nz, &z, id, &ret, how) == 0);
    CHECK(zmat_run(nz, z, &nout, &out, id, &ret, 0) == 0);
    CHECK(nout == n && out && !memcmp(in, out, n));
    zmat_free(&out);
    zmat_free(&z);
    CHECK(z == NULL);
    zmat_free(&z);
    return nz;
}

static void compression(void) {
    const size_t n = 9u << 20;
    unsigned char* in = (unsigned char*)malloc(n), *z = NULL, *out = NULL;
    size_t nz, nout, *idx = NULL, nidx = 0;
    int ret;
    TZMatFlags how;
    const char* names[] = {"zlib", "gzip", "base64", ""};
    char key[] = "GZip", none[] = "zip";

    for (size_t i = 0; i < n; i++) {
        in[i] = (unsigned char)((i * i) >> 12);
    }
    for (int id = zmZlib; id <= zmGzip; id++) {
        CHECK(around(in, 1, id, 1) > 0 && around(in, 100000, id, -9) <= around(in, 100000, id, -1));
        CHECK(around(in, n, id, 1) < n);
        /* in blocks, whatever the number of threads; with an index, and without one */
        for (int threads = 1; threads <= 3; threads += 2) {
            for (int level = -9; level <= 1; level += level == -1 ? 2 : 4) {
                how.iscompress = 0;
                how.param.clevel = (char)level;
                how.param.nthread = (char)threads;
                nz = nout = 0;
                CHECK(zmat_run_indexed(n, in, &nz, &z, id, &ret, how.iscompress, &idx, &nidx) == 0);
                CHECK(nidx == 8 && idx && idx[7] == n);
                how.param.clevel = 0;
                CHECK(zmat_run_indexed(nz, z, &nout, &out, id, &ret, how.iscompress, &idx, &nidx) == 0);
                CHECK(nout == n && !memcmp(in, out, n));
                zmat_free(&out);
                CHECK(zmat_run(nz, z, &nout, &out, id, &ret, 0) == 0 && nout == n && !memcmp(in, out, n));
                zmat_free(&out);
                if (nz > (4u << 20)) {          /* an index that does not fit is not used */
                    for (int k = 0; k < 4; k++) {
                        const size_t old = idx[k];
                        idx[k] = k == 1 ? 5 : k == 2 ? old - 1 : k == 3 ? old + 1 : n;
                        CHECK(zmat_run_indexed(nz, z, &nout, &out, id, &ret, how.iscompress, &idx, &nidx) == 0);
                        CHECK(nout == n && !memcmp(in, out, n));
                        zmat_free(&out);
                        idx[k] = old;
                    }
                }
                zmat_free(&z);
                free(idx);
                idx = NULL;
            }
        }
        CHECK(zmat_encode(n, in, &nz, &z, id, &ret) == 0 && zmat_decode(nz, z, &nout, &out, id, &ret) == 0);
        CHECK(nout == n && !memcmp(in, out, n));
        zmat_free(&out);
        /* damaged and cut short */
        CHECK(zmat_run(nz / 2, z, &nout, &out, id, &ret, 0) < 0 && out == NULL);
        memset(z + 2000, 0xff, 5000);
        CHECK(zmat_run(nz, z, &nout, &out, id, &ret, 0) < 0 && out == NULL);
        zmat_free(&z);
        CHECK(zmat_run(40, in, &nout, &out, id, &ret, 0) < 0 && out == NULL);
        how.iscompress = 0;                     /* one stream, the number of threads left open */
        how.param.clevel = 1;
        how.param.nthread = -1;
        CHECK(zmat_run_indexed(n, in, &nz, &z, id, &ret, how.iscompress, &idx, &nidx) == 0 && idx == NULL && nidx == 0);
        zmat_free(&z);
    }
    CHECK(zmat_run(0, in, &nz, &z, zmZlib, &ret, 1) == -1);
    CHECK(zmat_run(5, in, &nz, &z, zmUnknown, &ret, 1) < 0 && zmat_run(5, in, &nz, &z, zmUnknown, &ret, 0) < 0);
    CHECK(!strcmp(zmat_error(0), "No error") && strlen(zmat_error(1)) > 0 && strstr(zmat_error(-1), "unknown"));
    CHECK(zmat_keylookup(key, names) == 1 && zmat_keylookup(none, names) == -1);

    /* base64, RFC 4648 section 10 */
    {
        static const char* const plain = "foobar";
        static const char* const coded[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
        static const char* const wrong[] = {"Zg=", "Z", "====", "Zg==Zg", "!?"};
        for (size_t k = 1; k <= 6; k++) {
            z = base64_encode((const unsigned char*)plain, k, &nz, 1);
            CHECK(z && nz == strlen(coded[k]) && !strcmp((char*)z, coded[k]));
            out = base64_decode(z, nz, &nout);
            CHECK(out && nout == k && !memcmp(out, plain, k));
            free(out);
            free(z);
        }
        for (size_t k = 0; k < 5; k++) {
            CHECK(zmat_run(strlen(wrong[k]), (unsigned char*)wrong[k], &nout, &out, zmBase64, &ret, 0) < 0);
        }
        CHECK(base64_encode(in, (size_t) -1, &nz, 1) == NULL);
        for (int mode = 1; mode <= 3; mode++) {     /* one line; lines of 72; and a last line feed */
            for (size_t k = 50; k < 60; k++) {
                z = base64_encode(in, k, &nz, mode);
                CHECK(z && strlen((char*)z) == nz && (mode < 3 || z[nz - 1] == '\n') && (mode > 1 || !strchr((char*)z, '\n')));
                out = base64_decode(z, nz, &nout);
                CHECK(out && nout == k && !memcmp(out, in, k));
                free(out);
                free(z);
            }
        }
        out = base64_decode((const unsigned char*)"Z m\n9 v", 7, &nout);
        CHECK(out && nout == 3 && !memcmp(out, "foo", 3));
        free(out);
        CHECK(around(in, 100000, zmBase64, 1) == 133336);
    }

    /* a gzip member with every optional field (RFC 1952), and each way it can be damaged */
    {
        unsigned char m[300], t[300];
        size_t at = 10, body, len;
        unsigned long crc = 0xffffffffu;
        CHECK(zmat_run(200, in, &nz, &z, zmGzip, &ret, 1) == 0 && nz < 200);
        memcpy(m, z, 10);
        m[3] = 4 | 8 | 16 | 2;
        memcpy(m + at, "\x03\x00xyzname\0comment\0", 18);
        at += 18;
        for (size_t i = 0; i < at; i++) {       /* CRC-32 of the header, bit by bit */
            crc ^= m[i];
            for (int b = 0; b < 8; b++) {
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
            }
        }
        crc ^= 0xffffffffu;
        m[at++] = (unsigned char)(crc & 0xff);
        m[at++] = (unsigned char)((crc >> 8) & 0xff);
        body = at;
        memcpy(m + at, z + 10, nz - 10);
        len = at + nz - 10;
        zmat_free(&z);
        CHECK(zmat_run(len, m, &nout, &out, zmGzip, &ret, 0) == 0 && nout == 200 && !memcmp(out, in, 200));
        zmat_free(&out);
        for (int k = 0; k < 9; k++) {
            size_t l = len;
            memcpy(t, m, len);
            switch (k) {
                case 0: t[1] = 0; break;                        /* not gzip */
                case 1: t[2] = 7; break;                        /* not deflate */
                case 2: t[3] |= 0x40; break;                    /* a reserved flag */
                case 3: t[10] = t[11] = 0xff; break;            /* an extra field past the end */
                case 4: t[body - 1] ^= 1; break;                /* header checksum */
                case 5: t[len - 8] ^= 1; break;                 /* data checksum */
                case 6: t[len - 4] ^= 1; break;                 /* length */
                case 7: memset(t + body, 0xff, 20); break;      /* data */
                default: l = 15; break;
            }
            CHECK(zmat_run(l, t, &nout, &out, zmGzip, &ret, 0) < 0 && out == NULL);
        }
        memcpy(t, m, len);                      /* a name, then a comment, that never end */
        memset(t + 15, 'n', len - 15);
        CHECK(zmat_run(len, t, &nout, &out, zmGzip, &ret, 0) < 0);
        memcpy(t, m, len);
        memset(t + 20, 'n', len - 20);
        CHECK(zmat_run(len, t, &nout, &out, zmGzip, &ret, 0) < 0);
    }
    free(in);
}

int main(void) {
    nh5_t f;

    f = nh5_open("native.h5", "w");
    CHECK(f > 0);
    types(f);
    tree(f);
    data(f);
    virtuals(f);
    filters(f);
    stored_types(f);
    CHECK(nh5_flush(f) == 0 && nh5_close(f) == 0);
    remove("other.h5");
    files();
    parallel();
    compression();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
