/*
 * Dataspaces, datatypes, property lists, filters, errors and identifiers: everything of the
 * HDF5 API that needs no file, or nearly none. See h5api.h.
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "h5api.h"

#define BAD ((hid_t)0x7777777)

static void show_dims(const char* what, int n, const hsize_t* d) {
    int i;
    printf(" %s", what);
    for (i = 0; i < n; i++) {
        printf(d[i] == H5S_UNLIMITED ? " unlimited" : " %lld", (long long)d[i]);
    }
}

static void show_space(const char* what, hid_t s) {
    hsize_t d[8], m[8], b[256];
    int r = H5Sget_simple_extent_ndims(s), i;
    printf("%s: type %d rank %d points %lld simple %d", what, (int)H5Sget_simple_extent_type(s), r,
           (long long)H5Sget_simple_extent_npoints(s), (int)H5Sis_simple(s));
    if (H5Sget_simple_extent_dims(s, d, m) > 0) {
        show_dims("dims", r, d);
        show_dims("max", r, m);
    }
    if (H5Sget_simple_extent_type(s) == H5S_NULL) {
        printf("\n");
        return;
    }
    printf("; selection %d points %lld valid %d", (int)H5Sget_select_type(s), (long long)H5Sget_select_npoints(s), (int)H5Sselect_valid(s));
    if (r > 0 && H5Sget_select_bounds(s, d, m) >= 0) {
        show_dims("from", r, d);
        show_dims("to", r, m);
    }
    if (H5Sget_select_type(s) == H5S_SEL_HYPERSLABS) {
        const hssize_t n = H5Sget_select_hyper_nblocks(s);
        printf(" regular %d blocks %lld", (int)H5Sis_regular_hyperslab(s), (long long)n);
        if (n > 0 && n * 2 * r <= 256 && H5Sget_select_hyper_blocklist(s, 0, n, b) >= 0) {
            for (i = 0; i < n; i++) {
                show_dims(i ? "," : ":", 2 * r, b + 2 * r * i);
            }
        }
    }
    if (H5Sget_select_type(s) == H5S_SEL_POINTS) {
        const hssize_t n = H5Sget_select_elem_npoints(s);
        printf(" listed %lld", (long long)n);
        if (n * r <= 256 && H5Sget_select_elem_pointlist(s, 0, n, b) >= 0) {
            for (i = 0; i < n; i++) {
                show_dims(i ? "," : ":", r, b + r * i);
            }
        }
    }
    printf("\n");
}

static herr_t sum_element(void* e, hid_t t, unsigned nd, const hsize_t* pt, void* data) {
    (void)t;
    printf(" (%d", (int)pt[0]);
    if (nd > 1) {
        printf(",%d", (int)pt[1]);
    }
    printf(")=%d", *(int*)e);
    *(int*)data += *(int*)e;
    return *(int*)e == 99 ? 5 : 0;
}

static void spaces(void) {
    hsize_t d2[2] = {6, 8}, m2[2] = {H5S_UNLIMITED, 8}, d1[1] = {48}, st[2] = {1, 2}, sd[2] = {2, 3}, ct[2] = {2, 2}, bk[2] = {1, 2};
    hsize_t pts[3][2] = {{5, 7}, {0, 0}, {2, 3}}, more[1][2] = {{1, 1}}, out[2] = {9, 9}, s1[2], s2[2], s3[2], s4[2];
    hssize_t off[2] = {1, 0}, off2[2] = {4, 0};
    hid_t s = H5Screate_simple(2, d2, m2), t, n = H5Screate(H5S_NULL), c = H5Screate(H5S_SCALAR), e;
    int buf[6][8], i, j, sum = 0, fill = 7;
    double dfill = 3.0;
    H5S_seloper_t ops[7] = {H5S_SELECT_SET, H5S_SELECT_OR, H5S_SELECT_AND, H5S_SELECT_XOR, H5S_SELECT_NOTB, H5S_SELECT_NOTA, H5S_SELECT_APPEND};
    printf("---- dataspaces\n");
    show_space("simple", s);
    show_space("null", n);
    show_space("scalar", c);
    e = H5Screate(H5S_SIMPLE);
    OK(H5Sset_extent_simple(e, 2, d2, NULL));
    show_space("extent set", e);
    P(H5Sextent_equal(s, e));
    OK(H5Sextent_copy(e, s));
    P(H5Sextent_equal(s, e));
    show_space("extent copied", e);
    OK(H5Sset_extent_none(e));
    show_space("no extent", e);
    OK(H5Sclose(e));

    OK(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, sd, ct, bk));
    show_space("pattern", s);
    OK(H5Sget_regular_hyperslab(s, s1, s2, s3, s4));
    show_dims("start", 2, s1);
    show_dims("stride", 2, s2);
    show_dims("count", 2, s3);
    show_dims("block", 2, s4);
    printf("\n");
    t = H5Scopy(s);
    show_space("its copy", t);
    OK(H5Soffset_simple(t, off));
    show_space("moved by a row", t);
    OK(H5Soffset_simple(t, off2));
    P(H5Sselect_valid(t));
    OK(H5Sclose(t));

    /* combinations of two boxes, and of a box with everything and with nothing */
    for (i = 0; i < 7; i++) {
        hsize_t a0[2] = {0, 0}, a1[2] = {3, 4}, b0[2] = {2, 2}, b1[2] = {3, 4};
        char name[40];
        herr_t r;
        t = H5Screate_simple(2, d2, NULL);
        OK(H5Sselect_hyperslab(t, H5S_SELECT_SET, a0, NULL, a1, NULL));
        r = H5Sselect_hyperslab(t, ops[i], b0, NULL, b1, NULL);
        sprintf(name, "box op %d box%s", (int)ops[i], r < 0 ? " refused" : "");
        show_space(name, t);
        if (r >= 0) {
            OK(H5Sselect_all(t));
            OK(H5Sselect_hyperslab(t, ops[i], b0, NULL, b1, NULL));
            sprintf(name, "all op %d box", (int)ops[i]);
            show_space(name, t);
            OK(H5Sselect_none(t));
            OK(H5Sselect_hyperslab(t, ops[i], b0, NULL, b1, NULL));
            sprintf(name, "none op %d box", (int)ops[i]);
            show_space(name, t);
        }
        OK(H5Sclose(t));
    }
    OK(H5Sselect_none(s));
    show_space("none", s);
    F(H5Sget_select_bounds(s, s1, s2));
    OK(H5Sselect_all(s));
    show_space("all", s);

    /* points */
    OK(H5Sselect_elements(s, H5S_SELECT_SET, 3, &pts[0][0]));
    show_space("points", s);
    OK(H5Sselect_elements(s, H5S_SELECT_APPEND, 1, &more[0][0]));
    show_space("one appended", s);
    OK(H5Sselect_elements(s, H5S_SELECT_PREPEND, 1, &more[0][0]));
    show_space("one put first", s);
    STRICT(H5Sselect_elements(s, H5S_SELECT_SET, 1, out));
    (void)out;
    F(H5Sselect_elements(s, H5S_SELECT_OR, 1, &more[0][0]));
    F(H5Sselect_hyperslab(s, H5S_SELECT_OR, st, NULL, ct, NULL));

    /* same shape */
    OK(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, NULL, ct, NULL));
    t = H5Screate_simple(2, d2, NULL);
    OK(H5Sselect_hyperslab(t, H5S_SELECT_SET, sd, NULL, ct, NULL));
    P(H5Sselect_shape_same(s, t));
    OK(H5Sselect_hyperslab(t, H5S_SELECT_SET, st, sd, ct, NULL));
    P(H5Sselect_shape_same(s, t));
    ct[1] = 3;
    OK(H5Sselect_hyperslab(t, H5S_SELECT_SET, st, NULL, ct, NULL));
    P(H5Sselect_shape_same(s, t));
    s1[0] = 1, s1[1] = 4;
    OK(H5Sselect_hyperslab(t, H5S_SELECT_SET, st, NULL, s1, NULL));
    P(H5Sselect_shape_same(s, t));
    OK(H5Sclose(t));
    t = H5Screate_simple(1, d1, NULL);
    OK(H5Sselect_all(s));
    P(H5Sselect_shape_same(s, t));
    OK(H5Sclose(t));

    /* memory operations on a selection */
    for (i = 0; i < 6; i++)
        for (j = 0; j < 8; j++) {
            buf[i][j] = 10 * i + j;
        }
    OK(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, sd, bk, NULL));
    OK(H5Dfill(&fill, H5T_NATIVE_INT, buf, H5T_NATIVE_INT, s));
    OK(H5Diterate(buf, H5T_NATIVE_INT, s, sum_element, &sum));
    printf(" sum %d\n", sum);
    OK(H5Dfill(&dfill, H5T_NATIVE_DOUBLE, buf, H5T_NATIVE_INT, s));
    OK(H5Dfill(NULL, H5T_NATIVE_INT, &buf[0][0], H5T_NATIVE_INT, c));
    OK(H5Sselect_elements(s, H5S_SELECT_SET, 3, &pts[0][0]));
    buf[0][0] = 99;
    P(H5Diterate(buf, H5T_NATIVE_INT, s, sum_element, &sum));
    printf(" sum %d\n", sum);

    /* what cannot be */
    d2[0] = 6;
    m2[0] = 3;
    F(H5Screate_simple(2, d2, m2));
    F(H5Screate_simple(-1, d2, NULL));
    F(H5Screate_simple(40, d2, NULL));
    F(H5Screate((H5S_class_t)9));
    sd[0] = 0;
    F(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, sd, ct, NULL));
    sd[0] = 1;
    bk[0] = 2;
    F(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, sd, ct, bk));
    F(H5Sselect_hyperslab(c, H5S_SELECT_SET, st, NULL, ct, NULL));
    F(H5Sselect_hyperslab(s, (H5S_seloper_t)77, st, NULL, ct, NULL));
    OK(H5Sselect_all(n));
    F(H5Sget_select_elem_npoints(c));
    F(H5Sget_select_hyper_nblocks(c));
    F(H5Sget_regular_hyperslab(s, s1, s2, s3, s4));
    OK(H5Sclose(s));
    OK(H5Sclose(n));
    OK(H5Sclose(c));
    F(H5Sclose(s));
}

static void show_type(const char* what, hid_t t) {
    const H5T_class_t c = H5Tget_class(t);
    size_t a = 0, b = 0, d = 0, e = 0, f = 0;
    H5T_pad_t lo = H5T_PAD_ERROR, hi = H5T_PAD_ERROR;
    printf("%s: class %d size %d order %d", what, (int)c, (int)H5Tget_size(t), (int)H5Tget_order(t));
    if (c == H5T_INTEGER || c == H5T_FLOAT || c == H5T_BITFIELD) {
        OK(H5Tget_pad(t, &lo, &hi));
        printf(" precision %d offset %d pad %d %d", (int)H5Tget_precision(t), (int)H5Tget_offset(t), (int)lo, (int)hi);
    }
    if (c == H5T_INTEGER) {
        printf(" sign %d", (int)H5Tget_sign(t));
    }
    if (c == H5T_FLOAT) {
        OK(H5Tget_fields(t, &a, &b, &d, &e, &f));
        printf(" fields %d %d %d %d %d bias %d norm %d inner %d", (int)a, (int)b, (int)d, (int)e, (int)f, (int)H5Tget_ebias(t),
               (int)H5Tget_norm(t), (int)H5Tget_inpad(t));
    }
    if (c == H5T_STRING) {
        printf(" variable %d charset %d padding %d", (int)H5Tis_variable_str(t), (int)H5Tget_cset(t), (int)H5Tget_strpad(t));
    }
    printf("\n");
}

typedef struct {
    short a;
    double b;
    hvl_t c;
    char s[6];
} rec_t;

static void types(void) {
    hid_t all[22] = {H5T_NATIVE_SCHAR, H5T_NATIVE_UCHAR, H5T_NATIVE_SHORT, H5T_NATIVE_USHORT, H5T_NATIVE_INT, H5T_NATIVE_UINT,
                     H5T_NATIVE_LLONG, H5T_NATIVE_ULLONG, H5T_NATIVE_FLOAT, H5T_NATIVE_DOUBLE, H5T_STD_I16BE, H5T_STD_U32BE,
                     H5T_STD_I64LE, H5T_IEEE_F32BE, H5T_IEEE_F64LE, H5T_C_S1, H5T_FORTRAN_S1, H5T_STD_REF_OBJ, H5T_STD_REF_DSETREG,
                     H5T_STD_B8LE, H5T_STD_B32BE, H5T_NATIVE_OPAQUE};
    hid_t t, u, v, w, x;
    char name[32], *s;
    int i, e0 = 5, e1 = -2, back = 0, conv[4] = {1, -2, 300, 70000};
    hsize_t dim[2] = {3, 4}, got[2];
    size_t n = 0;
    unsigned char enc[1024];
    rec_t r;
    hvl_t h;
    int seq[3] = {4, 5, 6};
    printf("---- datatypes\n");
    for (i = 0; i < 22; i++) {
        sprintf(name, "type %d", i);
        show_type(name, all[i]);
    }
    F(H5Tset_size(H5T_NATIVE_INT, 2));
    F(H5Tclose(H5T_NATIVE_INT));

    /* integers */
    t = H5Tcopy(H5T_NATIVE_INT);
    P(H5Tequal(t, H5T_NATIVE_INT));
    OK(H5Tset_order(t, H5T_ORDER_BE));
    P(H5Tequal(t, H5T_STD_I32BE));
    OK(H5Tset_sign(t, H5T_SGN_NONE));
    P(H5Tequal(t, H5T_STD_U32BE));
    OK(H5Tset_size(t, 8));
    show_type("bigger", t);
    OK(H5Tset_precision(t, 11));
    show_type("11 bits", t);
    OK(H5Tset_offset(t, 3));
    show_type("moved 3 bits", t);
    OK(H5Tset_pad(t, H5T_PAD_ONE, H5T_PAD_ZERO));
    show_type("padded", t);
    OK(H5Tset_precision(t, 64));
    show_type("64 bits", t);
    OK(H5Tset_size(t, 2));
    show_type("2 bytes", t);
    F(H5Tset_precision(t, 0));
    F(H5Tset_order(t, (H5T_order_t)9));
    F(H5Tset_cset(t, H5T_CSET_UTF8));
    F(H5Tget_cset(t));
    F(H5Tset_strpad(t, H5T_STR_NULLPAD));
    F(H5Tget_strpad(t));
    F(H5Tset_tag(t, "x"));
    F(H5Tget_nmembers(t));
    F(H5Tget_member_class(t, 0));
    F(H5Tget_array_ndims(t));
    F(H5Tget_super(t));
    F(H5Tget_ebias(t));
    F(H5Tset_ebias(t, 5));
    F(H5Tget_norm(t));
    F(H5Tget_inpad(t));
    F(H5Tpack(t));
    F(H5Tinsert(t, "x", 0, H5T_NATIVE_CHAR));
    F(H5Tenum_insert(t, "x", &e0));
    F(H5Tset_size(t, H5T_VARIABLE));
    P(H5Tget_tag(t) == NULL);
    OK(H5Tlock(t));
    F(H5Tset_size(t, 4));
    OK(H5Tclose(H5Tcopy(t)));

    /* floats */
    t = H5Tcopy(H5T_IEEE_F32LE);
    OK(H5Tset_size(t, 8));
    show_type("float of 8 bytes", t);
    OK(H5Tclose(t));
    t = H5Tcopy(H5T_IEEE_F64LE);
    OK(H5Tset_fields(t, 31, 23, 8, 0, 23));
    OK(H5Tset_precision(t, 32));
    OK(H5Tset_size(t, 4));
    OK(H5Tset_ebias(t, 127));
    show_type("made from a double", t);
    P(H5Tequal(t, H5T_IEEE_F32LE));
    OK(H5Tset_norm(t, H5T_NORM_NONE));
    P(H5Tget_norm(t));
    OK(H5Tset_norm(t, H5T_NORM_MSBSET));
    P(H5Tget_norm(t));
    OK(H5Tset_norm(t, H5T_NORM_IMPLIED));
    OK(H5Tset_inpad(t, H5T_PAD_ONE));
    P(H5Tget_inpad(t));
    F(H5Tset_sign(t, H5T_SGN_2));
    F(H5Tget_sign(t));
    OK(H5Tclose(t));

    /* strings */
    t = H5Tcreate(H5T_STRING, 7);
    show_type("string", t);
    OK(H5Tset_strpad(t, H5T_STR_SPACEPAD));
    OK(H5Tset_cset(t, H5T_CSET_UTF8));
    show_type("string", t);
    F(H5Tset_size(t, 0));
    OK(H5Tset_size(t, H5T_VARIABLE));
    show_type("string", t);
    P(H5Tdetect_class(t, H5T_STRING));
    P(H5Tdetect_class(t, H5T_VLEN));
    OK(H5Tclose(t));
    t = H5Tcreate(H5T_STRING, H5T_VARIABLE);
    show_type("string", t);
    OK(H5Tclose(t));

    /* opaque */
    t = H5Tcreate(H5T_OPAQUE, 5);
    OK(H5Tset_tag(t, "a tag"));
    s = H5Tget_tag(t);
    printf("tag '%s'\n", s);
    H5free_memory(s);
    show_type("opaque", t);
    F(H5Tset_order(t, H5T_ORDER_LE));
    OK(H5Tclose(t));

    /* enum */
    t = H5Tenum_create(H5T_NATIVE_INT);
    OK(H5Tenum_insert(t, "five", &e0));
    OK(H5Tenum_insert(t, "minus two", &e1));
    F(H5Tenum_insert(t, "five", &back));
    F(H5Tenum_insert(t, "cinq", &e0));
    P(H5Tget_nmembers(t));
    P(H5Tget_member_index(t, "minus two"));
    F(H5Tget_member_index(t, "nobody"));
    P(H5Tget_member_class(t, 0));
    OK(H5Tget_member_value(t, 1, &back));
    P(back);
    F(H5Tget_member_value(t, 2, &back));
    OK(H5Tenum_valueof(t, "five", &back));
    P(back);
    F(H5Tenum_valueof(t, "six", &back));
    OK(H5Tenum_nameof(t, &e1, name, sizeof(name)));
    printf("name '%s'\n", name);
    back = 77;
    F(H5Tenum_nameof(t, &back, name, sizeof(name)));
    P(H5Tget_order(t));
    P(H5Tget_sign(t));
    F(H5Tget_member_type(t, 0));
    u = H5Tget_super(t);
    P(H5Tequal(u, H5T_NATIVE_INT));
    OK(H5Tclose(u));
    u = H5Tcopy(t);
    P(H5Tequal(t, u));
    back = 8;
    OK(H5Tenum_insert(u, "eight", &back));
    P(H5Tequal(t, u));
    OK(H5Tclose(u));
    OK(H5Tclose(t));
    t = H5Tcreate(H5T_ENUM, 2);
    show_type("enum made", t);
    OK(H5Tset_order(t, H5T_ORDER_BE));
    P(H5Tget_order(t));
    OK(H5Tclose(t));
    F(H5Tenum_create(H5T_NATIVE_DOUBLE));
    F(H5Tcreate(H5T_ARRAY, 4));
    STRICT(H5Tcreate(H5T_INTEGER, 4));
    STRICT(H5Tset_pad(H5T_NATIVE_INT, H5T_PAD_BACKGROUND, H5T_PAD_ZERO));

    /* arrays and lists */
    t = H5Tarray_create2(H5T_NATIVE_SHORT, 2, dim);
    show_type("array", t);
    P(H5Tget_array_ndims(t));
    OK(H5Tget_array_dims2(t, got));
    OK(H5Tget_array_dims1(t, got, NULL));
    printf("array %d x %d\n", (int)got[0], (int)got[1]);
    u = H5Tarray_create1(H5T_NATIVE_SHORT, 2, dim, NULL);
    P(H5Tequal(t, u));
    OK(H5Tclose(u));
    v = H5Tvlen_create(t);
    show_type("list", v);
    P(H5Tdetect_class(v, H5T_ARRAY));
    P(H5Tdetect_class(v, H5T_INTEGER));
    P(H5Tdetect_class(v, H5T_FLOAT));
    u = H5Tget_super(v);
    P(H5Tequal(t, u));
    STRICT(H5Tset_size(v, 4));
    OK(H5Tclose(u));
    OK(H5Tclose(v));
    OK(H5Tclose(t));

    /* records */
    t = H5Tcreate(H5T_COMPOUND, sizeof(rec_t));
    v = H5Tvlen_create(H5T_NATIVE_INT);
    x = H5Tcopy(H5T_C_S1);
    OK(H5Tset_size(x, 6));
    OK(H5Tinsert(t, "s", HOFFSET(rec_t, s), x));
    OK(H5Tinsert(t, "c", HOFFSET(rec_t, c), v));
    OK(H5Tinsert(t, "b", HOFFSET(rec_t, b), H5T_NATIVE_DOUBLE));
    OK(H5Tinsert(t, "a", HOFFSET(rec_t, a), H5T_NATIVE_SHORT));
    F(H5Tinsert(t, "a", 2, H5T_NATIVE_SHORT));
    F(H5Tinsert(t, "z", sizeof(rec_t), H5T_NATIVE_SHORT));
    P(H5Tget_nmembers(t));
    P(H5Tget_member_index(t, "b"));
    P(H5Tget_member_offset(t, 2) == HOFFSET(rec_t, b));
    P(H5Tget_member_class(t, 1));
    F(H5Tget_member_class(t, 9));
    F(H5Tget_member_type(t, 9));
    P(H5Tget_member_name(t, 9) == NULL);
    F(H5Tget_member_value(t, 0, &back));
    P(H5Tdetect_class(t, H5T_VLEN));
    P(H5Tdetect_class(t, H5T_OPAQUE));
    P(H5Tget_order(t));
    F(H5Tset_size(t, 4));
    OK(H5Tset_size(t, sizeof(rec_t) + 8));
    P(H5Tget_size(t) == sizeof(rec_t) + 8);
    u = H5Tcopy(t);
    OK(H5Tpack(u));
    P(H5Tget_size(u) == 6 + sizeof(hvl_t) + 8 + 2);
    P(H5Tequal(t, u));
    w = H5Tget_native_type(u, H5T_DIR_ASCEND);
    P(H5Tget_nmembers(w));
    OK(H5Tclose(w));

    /* encoded and decoded */
    OK(H5Tencode(u, NULL, &n));
    P(n > 20 && n < sizeof(enc));
    OK(H5Tencode(u, enc, &n));
    w = H5Tdecode(enc);
    P(H5Tequal(u, w));
    OK(H5Tclose(w));
    OK(H5Tclose(u));

    /* conversions in memory */
    OK(H5Tconvert(H5T_NATIVE_INT, H5T_NATIVE_SHORT, 4, conv, NULL, H5P_DEFAULT));
    printf("as shorts: %d %d %d %d\n", ((short*)conv)[0], ((short*)conv)[1], ((short*)conv)[2], ((short*)conv)[3]);
    OK(H5Tconvert(H5T_NATIVE_SHORT, H5T_STD_I32BE, 4, conv, NULL, H5P_DEFAULT));
    printf("big-endian:");
    for (i = 0; i < 16; i++) {
        printf(" %d", ((unsigned char*)conv)[i]);
    }
    printf("\n");
    F(H5Tconvert(H5T_NATIVE_INT, H5T_C_S1, 1, conv, NULL, H5P_DEFAULT));
    memset(&r, 0, sizeof(r));
    h.len = 3;
    h.p = seq;
    (void)h;
    OK(H5Tclose(t));
    OK(H5Tclose(v));
    OK(H5Tclose(x));

    /* native types of foreign ones */
    for (i = 10; i < 15; i++) {
        t = H5Tget_native_type(all[i], H5T_DIR_DEFAULT);
        sprintf(name, "native of %d", i);
        show_type(name, t);
        OK(H5Tclose(t));
    }
    P(H5Tcommitted(H5T_NATIVE_INT));
    P(H5Tis_variable_str(H5T_C_S1));
}

static void lists(void) {
    hid_t cls[12] = {H5P_FILE_CREATE, H5P_FILE_ACCESS, H5P_DATASET_CREATE, H5P_DATASET_ACCESS, H5P_DATASET_XFER, H5P_GROUP_CREATE,
                     H5P_LINK_CREATE, H5P_LINK_ACCESS, H5P_OBJECT_COPY, H5P_ATTRIBUTE_CREATE, H5P_DATATYPE_CREATE, H5P_STRING_CREATE};
    hid_t p, q, c, d;
    int i, mdc = 0;
    char* s, name[32], prefix[32];
    unsigned a, b, e, f, cd[8] = {3, 4};
    size_t x, y, n;
    double w;
    hsize_t h, k, dim[2] = {4, 5}, zero[2] = {4, 0}, got[2];
    hbool_t yes;
    H5F_libver_t lo, hi;
    H5F_close_degree_t deg;
    H5T_cset_t cset;
    H5D_alloc_time_t at;
    H5D_fill_time_t ft;
    H5D_fill_value_t fv;
    H5D_vds_view_t view;
    int fill = 9, fback = 0;
    double dback = 0;
    printf("---- property lists\n");
    for (i = 0; i < 12; i++) {
        p = H5Pcreate(cls[i]);
        c = H5Pget_class(p);
        s = H5Pget_class_name(c);
        printf("class %d: %s, is one %d, is a file access list %d\n", i, s, (int)H5Pisa_class(p, cls[i]), (int)H5Pisa_class(p, H5P_FILE_ACCESS));
        H5free_memory(s);
        OK(H5Pclose_class(c));
        q = H5Pcopy(p);
        P(H5Pequal(p, q));
        P(H5Iget_type(q));
        OK(H5Pclose(p));
        OK(H5Pclose(q));
    }
    c = H5Pget_class_parent(H5P_DATASET_ACCESS);
    P(c >= 0);
    OK(H5Pclose_class(c));
    F(H5Pcreate(H5T_NATIVE_INT));
    F(H5Pcreate(BAD));

    /* files */
    p = H5Pcreate(H5P_FILE_CREATE);
    OK(H5Pget_userblock(p, &h));
    P(h);
    OK(H5Pset_userblock(p, 1024));
    OK(H5Pget_userblock(p, &h));
    P(h);
    F(H5Pset_userblock(p, 100));
    F(H5Pset_userblock(p, 1000));
    OK(H5Pset_sizes(p, 8, 8));
    OK(H5Pget_sizes(p, &x, &y));
    P(x * 100 + y);
    F(H5Pset_sizes(p, 3, 8));
    OK(H5Pget_sym_k(p, &a, &b));
    P(a * 1000 + b);
    OK(H5Pset_sym_k(p, 20, 10));
    OK(H5Pget_sym_k(p, &a, &b));
    P(a * 1000 + b);
    OK(H5Pget_istore_k(p, &a));
    P(a);
    OK(H5Pset_istore_k(p, 64));
    OK(H5Pget_istore_k(p, &a));
    P(a);
    OK(H5Pget_version(p, &a, &b, &e, &f));
    OK(H5Pset_shared_mesg_nindexes(p, 0));
    OK(H5Pset_file_space_strategy(p, H5F_FSPACE_STRATEGY_NONE, 0, 1));
    OK(H5Pclose(p));

    p = H5Pcreate(H5P_FILE_ACCESS);
    P(H5Pget_driver(p) == H5FD_SEC2);
    OK(H5Pset_fapl_stdio(p));
    P(H5Pget_driver(p) == H5FD_STDIO);
    OK(H5Pset_fapl_core(p, 4096, 1));
    P(H5Pget_driver(p) == H5FD_CORE);
    OK(H5Pget_fapl_core(p, &x, &yes));
    P(x + yes);
    OK(H5Pset_fapl_sec2(p));
    P(H5Pget_driver(p) == H5FD_SEC2);
    OK(H5Pset_libver_bounds(p, H5F_LIBVER_V18, H5F_LIBVER_LATEST));
    OK(H5Pget_libver_bounds(p, &lo, &hi));
    P(lo == H5F_LIBVER_V18 && hi == H5F_LIBVER_LATEST);
    OK(H5Pget_fclose_degree(p, &deg));
    P(deg);
    OK(H5Pset_fclose_degree(p, H5F_CLOSE_STRONG));
    OK(H5Pget_fclose_degree(p, &deg));
    P(deg);
    OK(H5Pget_cache(p, &mdc, &x, &y, &w));
    printf("cache %d %d %g\n", (int)x, (int)y, w);
    OK(H5Pset_cache(p, 0, 101, 5000, 0.5));
    OK(H5Pget_cache(p, &mdc, &x, &y, &w));
    printf("cache %d %d %g\n", (int)x, (int)y, w);
    OK(H5Pget_sieve_buf_size(p, &x));
    P(x);
    OK(H5Pset_sieve_buf_size(p, 1234));
    OK(H5Pget_sieve_buf_size(p, &x));
    P(x);
    OK(H5Pget_alignment(p, &h, &k));
    printf("alignment %d %d\n", (int)h, (int)k);
    OK(H5Pset_alignment(p, 100, 512));
    OK(H5Pget_alignment(p, &h, &k));
    printf("alignment %d %d\n", (int)h, (int)k);
    OK(H5Pget_meta_block_size(p, &h));
    P(h);
    OK(H5Pset_meta_block_size(p, 2048));
    OK(H5Pget_small_data_block_size(p, &h));
    P(h);
    OK(H5Pset_small_data_block_size(p, 2048));
    OK(H5Pget_gc_references(p, &a));
    P(a);
    OK(H5Pset_gc_references(p, 0));
    OK(H5Pclose(p));

    /* links, groups, objects */
    p = H5Pcreate(H5P_LINK_CREATE);
    OK(H5Pget_create_intermediate_group(p, &a));
    P(a);
    OK(H5Pset_create_intermediate_group(p, 1));
    OK(H5Pget_create_intermediate_group(p, &a));
    P(a);
    OK(H5Pget_char_encoding(p, &cset));
    P(cset);
    OK(H5Pset_char_encoding(p, H5T_CSET_UTF8));
    OK(H5Pget_char_encoding(p, &cset));
    P(cset);
    OK(H5Pclose(p));
    p = H5Pcreate(H5P_LINK_ACCESS);
    OK(H5Pget_nlinks(p, &x));
    P(x);
    OK(H5Pset_nlinks(p, 16));
    OK(H5Pset_elink_prefix(p, "/nowhere"));
    OK(H5Pclose(p));
    p = H5Pcreate(H5P_GROUP_CREATE);
    OK(H5Pget_link_creation_order(p, &a));
    P(a);
    OK(H5Pset_link_creation_order(p, H5P_CRT_ORDER_TRACKED | H5P_CRT_ORDER_INDEXED));
    OK(H5Pget_link_creation_order(p, &a));
    P(a);
    OK(H5Pget_attr_creation_order(p, &a));
    P(a);
    OK(H5Pset_attr_creation_order(p, H5P_CRT_ORDER_TRACKED));
    OK(H5Pget_attr_creation_order(p, &a));
    P(a);
    OK(H5Pget_link_creation_order(p, &a));
    P(a);
    OK(H5Pget_link_phase_change(p, &a, &b));
    P(a * 100 + b);
    OK(H5Pset_link_phase_change(p, 20, 10));
    OK(H5Pget_link_phase_change(p, &a, &b));
    P(a * 100 + b);
    OK(H5Pget_attr_phase_change(p, &a, &b));
    P(a * 100 + b);
    OK(H5Pset_attr_phase_change(p, 5, 3));
    OK(H5Pget_attr_phase_change(p, &a, &b));
    P(a * 100 + b);
    OK(H5Pset_est_link_info(p, 4, 8));
    OK(H5Pset_local_heap_size_hint(p, 512));
    OK(H5Pget_obj_track_times(p, &yes));
    P(yes);
    OK(H5Pset_obj_track_times(p, 0));
    OK(H5Pget_obj_track_times(p, &yes));
    P(yes);
    OK(H5Pclose(p));
    p = H5Pcreate(H5P_OBJECT_COPY);
    OK(H5Pget_copy_object(p, &a));
    P(a);
    OK(H5Pset_copy_object(p, H5O_COPY_SHALLOW_HIERARCHY_FLAG));
    OK(H5Pget_copy_object(p, &a));
    P(a);
    OK(H5Pclose(p));

    /* transfers and access */
    p = H5Pcreate(H5P_DATASET_XFER);
    P(H5Pget_buffer(p, NULL, NULL));
    OK(H5Pset_buffer(p, 5000, NULL, NULL));
    P(H5Pget_buffer(p, NULL, NULL));
    P(H5Pget_edc_check(p));
    OK(H5Pset_edc_check(p, H5Z_ENABLE_EDC));
    OK(H5Pget_hyper_vector_size(p, &x));
    P(x);
    OK(H5Pset_hyper_vector_size(p, 1024));
    OK(H5Pclose(p));
    p = H5Pcreate(H5P_DATASET_ACCESS);
    OK(H5Pset_chunk_cache(p, 11, 2000, 0.25));
    OK(H5Pget_chunk_cache(p, &x, &y, &w));
    printf("chunk cache %d %d %g\n", (int)x, (int)y, w);
    OK(H5Pget_virtual_view(p, &view));
    P(view);
    OK(H5Pset_virtual_view(p, H5D_VDS_FIRST_MISSING));
    OK(H5Pget_virtual_view(p, &view));
    P(view);
    OK(H5Pget_virtual_printf_gap(p, &h));
    P(h);
    OK(H5Pset_virtual_printf_gap(p, 3));
    OK(H5Pget_virtual_printf_gap(p, &h));
    P(h);
    F(H5Pset_virtual_printf_gap(p, H5S_UNLIMITED));
    OK(H5Pset_virtual_prefix(p, "some/where"));
    P(H5Pget_virtual_prefix(p, prefix, sizeof(prefix)));
    printf("prefix '%s'\n", prefix);
    OK(H5Pclose(p));

    /* dataset creation */
    p = H5Pcreate(H5P_DATASET_CREATE);
    P(H5Pget_layout(p));
    F(H5Pget_chunk(p, 2, got));
    P(H5Pget_nfilters(p));
    P(H5Pall_filters_avail(p));
    OK(H5Pset_layout(p, H5D_COMPACT));
    P(H5Pget_layout(p));
    OK(H5Pget_alloc_time(p, &at));
    P(at);
    OK(H5Pset_layout(p, H5D_CONTIGUOUS));
    OK(H5Pget_alloc_time(p, &at));
    P(at);
    OK(H5Pset_chunk(p, 2, dim));
    P(H5Pget_layout(p));
    OK(H5Pget_alloc_time(p, &at));
    P(at);
    OK(H5Pset_alloc_time(p, H5D_ALLOC_TIME_EARLY));
    OK(H5Pget_alloc_time(p, &at));
    P(at);
    OK(H5Pget_fill_time(p, &ft));
    P(ft);
    OK(H5Pset_fill_time(p, H5D_FILL_TIME_NEVER));
    OK(H5Pget_fill_time(p, &ft));
    P(ft);
    F(H5Pset_chunk(p, 2, zero));
    F(H5Pset_chunk(p, 0, dim));
    F(H5Pset_chunk(p, 40, dim));
    P(H5Pget_chunk(p, 1, got));
    OK(H5Pget_chunk_opts(p, &a));
    P(a);
    OK(H5Pset_chunk_opts(p, 0));
    OK(H5Pfill_value_defined(p, &fv));
    P(fv);
    OK(H5Pget_fill_value(p, H5T_NATIVE_INT, &fback));
    P(fback);
    OK(H5Pset_fill_value(p, H5T_NATIVE_INT, &fill));
    OK(H5Pfill_value_defined(p, &fv));
    P(fv);
    OK(H5Pget_fill_value(p, H5T_NATIVE_DOUBLE, &dback));
    P(dback);
    OK(H5Pset_fill_value(p, H5T_NATIVE_INT, NULL));
    OK(H5Pfill_value_defined(p, &fv));
    P(fv);
    P(H5Pget_external_count(p));
    OK(H5Pset_shuffle(p));
    OK(H5Pset_deflate(p, 4));
    F(H5Pset_deflate(p, 10));
    OK(H5Pset_fletcher32(p));
    OK(H5Pset_nbit(p));
    OK(H5Pset_scaleoffset(p, H5Z_SO_INT, 2));
    F(H5Pset_scaleoffset(p, H5Z_SO_INT, -1));
    F(H5Pset_scaleoffset(p, (H5Z_SO_scale_type_t)7, 1));
    OK(H5Pset_filter(p, 300, H5Z_FLAG_OPTIONAL, 2, cd));
    P(H5Pall_filters_avail(p));
    P(H5Pget_nfilters(p));
    for (i = 0; i < H5Pget_nfilters(p); i++) {
        n = 2;
        f = 99;
        P(H5Pget_filter2(p, i, &a, &n, cd, sizeof(name), name, &f));
        printf("  flags %u name '%s' works %u", a, name, f);
        if (i != 3 && i != 4) {                 /* libhdf5 keeps room for more values in these */
            printf(" values %d", (int)n);
        }
        printf(n ? " first %u\n" : "\n", cd[0]);
    }
    n = 2;
    P(H5Pget_filter1(p, 1, &a, &n, cd, sizeof(name), name));
    F(H5Pget_filter2(p, 99, &a, &n, cd, sizeof(name), name, &f));
    n = 2;
    OK(H5Pget_filter_by_id2(p, H5Z_FILTER_DEFLATE, &a, &n, cd, sizeof(name), name, &f));
    P(cd[0]);
    F(H5Pget_filter_by_id2(p, 999, &a, &n, cd, sizeof(name), name, &f));
    cd[0] = 2;
    OK(H5Pmodify_filter(p, H5Z_FILTER_DEFLATE, H5Z_FLAG_OPTIONAL, 1, cd));
    STRICT(H5Pmodify_filter(p, 999, H5Z_FLAG_OPTIONAL, 1, cd));
    n = 2;
    cd[0] = 0;
    OK(H5Pget_filter_by_id2(p, H5Z_FILTER_DEFLATE, &a, &n, cd, sizeof(name), name, &f));
    P(cd[0]);
    OK(H5Premove_filter(p, 300));
    P(H5Pget_nfilters(p));
    OK(H5Premove_filter(p, H5Z_FILTER_ALL));
    P(H5Pget_nfilters(p));
    q = H5Pcopy(p);
    P(H5Pequal(p, q));
    OK(H5Pset_deflate(q, 1));
    P(H5Pequal(p, q));
    OK(H5Pclose(q));
    d = H5Screate_simple(2, dim, NULL);
    STRICT(H5Pset_virtual(p, d, "", "x", d));
    STRICT(H5Pset_virtual(p, d, "x", "", d));
    F(H5Pget_virtual_vspace(p, 3));
    OK(H5Sclose(d));
    OK(H5Pclose(p));
    F(H5Pset_layout(H5P_DEFAULT, H5D_CHUNKED));
}

static size_t negate(unsigned flags, size_t ncd, const unsigned* cd, size_t nbytes, size_t* size, void** buf) {
    size_t i;
    (void)flags;
    (void)ncd;
    (void)cd;
    (void)size;
    for (i = 0; i < nbytes; i++) {
        ((unsigned char*)*buf)[i] ^= 0xff;
    }
    return nbytes;
}

static herr_t walker(unsigned n, const H5E_error2_t* e, void* data) {
    (void)n;
    (*(int*)data)++;
    return e->desc && e->func_name ? 0 : -1;
}

static herr_t old_handler_count(hid_t stack, void* data) {
    (void)stack;
    (*(int*)data)++;
    return 0;
}

static void rest(void) {
    const H5Z_class2_t cls = {H5Z_CLASS_T_VERS, (H5Z_filter_t)301, 1, 1, "negate", NULL, NULL, negate};
    const H5Z_class2_t none = {H5Z_CLASS_T_VERS, (H5Z_filter_t)302, 1, 1, "none", NULL, NULL, NULL};
    unsigned a = 0, b = 0, c = 0;
    H5E_auto2_t fn;
    H5E_type_t et;
    void* data, *m;
    int n = 0;
    char msg[200];
    hid_t s, st;
    hbool_t safe;
    FILE* fp;
    printf("---- library\n");
    OK(H5open());
    OK(H5get_libversion(&a, &b, &c));
    P(a * 100 + b);
    OK(H5check_version(H5_VERS_MAJOR, H5_VERS_MINOR, H5_VERS_RELEASE));
    OK(H5garbage_collect());
    OK(H5set_free_list_limits(-1, -1, -1, -1, -1, -1));
    OK(H5is_library_threadsafe(&safe));
    m = H5allocate_memory(10, 1);
    P(((char*)m)[9]);
    m = H5resize_memory(m, 100);
    P(((char*)m)[9]);
    OK(H5free_memory(m));
    printf("---- filters\n");
    P(H5Zfilter_avail(H5Z_FILTER_DEFLATE));
    P(H5Zfilter_avail(H5Z_FILTER_SHUFFLE));
    P(H5Zfilter_avail(H5Z_FILTER_FLETCHER32));
    P(H5Zfilter_avail(H5Z_FILTER_NBIT));
    P(H5Zfilter_avail(H5Z_FILTER_SCALEOFFSET));
    P(H5Zfilter_avail(301));
    OK(H5Zget_filter_info(H5Z_FILTER_DEFLATE, &a));
    P(a);
    F(H5Zget_filter_info(301, &a));
    OK(H5Zregister(&cls));
    P(H5Zfilter_avail(301));
    OK(H5Zunregister(301));
    P(H5Zfilter_avail(301));
    F(H5Zregister(&none));
    printf("---- identifiers\n");
    s = H5Screate(H5S_SCALAR);
    P(H5Iget_type(s));
    P(H5Iget_ref(s));
    P(H5Iinc_ref(s));
    P(H5Iget_ref(s));
    P(H5Idec_ref(s));
    P(H5Iis_valid(s));
    F(H5Iget_file_id(s));
    P(H5Idec_ref(s));
    P(H5Iis_valid(s));
    P(H5Iget_type(s));
    P(H5Iget_type(H5T_NATIVE_INT));
    P(H5Iget_type(H5P_DATASET_CREATE));
    P(H5Iget_type(-1));
    P(H5Iis_valid(-1));
    P(H5Iis_valid(0));
    F(H5Iget_ref(BAD));
    F(H5Iinc_ref(BAD));
    F(H5Idec_ref(BAD));
    printf("---- errors\n");
    OK(H5Eget_auto2(H5E_DEFAULT, &fn, &data));
    P(fn == NULL);
    OK(H5Eset_auto2(H5E_DEFAULT, old_handler_count, &n));
    F(H5Sclose(BAD));
    P(n);
    OK(H5Eset_auto2(H5E_DEFAULT, fn, data));
    F(H5Sclose(BAD));
    P(n);
    P(H5Eget_num(H5E_DEFAULT) > 0);
    n = 0;
    OK(H5Ewalk2(H5E_DEFAULT, H5E_WALK_DOWNWARD, walker, &n));
    P(n > 0);
    fp = fopen("errors.txt", "w+");
    if (fp) {
        OK(H5Eprint2(H5E_DEFAULT, fp));
        P(ftell(fp) > 20);
        fclose(fp);
        remove("errors.txt");
    }
    P(H5Eget_msg(H5E_DEFAULT, &et, msg, sizeof(msg)) != 0);
    st = H5Eget_current_stack();
    P(st >= 0);
    OK(H5Eclose_stack(st));
    OK(H5Eclear2(H5E_DEFAULT));
    P(H5Eget_num(H5E_DEFAULT));
    OK(H5Ewalk2(H5E_DEFAULT, H5E_WALK_UPWARD, walker, &n));
    OK(H5dont_atexit() < 0 ? 0 : 0);
}

/* rarer calls and their errors */
static void more(void) {
    const hsize_t d[2] = {8, 9}, st[2] = {1, 0}, sr[2] = {3, 4}, ct[2] = {2, 2}, bl[2] = {2, 3}, pt[2] = {5, 5}, one = 1, zero[2] = {0, 0};
    hsize_t b[64];
    const unsigned cd[2] = {1, 2};
    unsigned u[3] = {0, 0, 0};
    hid_t s = H5Screate_simple(2, d, NULL), t, a, c, e = H5Screate(H5S_SCALAR), n = H5Screate(H5S_NULL);
    int val = 1;
    char* nm;

    printf("---- more\n");
    OK(H5open());
    F(H5Sget_select_hyper_blocklist(s, 0, 1, b));
    OK(H5Sselect_none(s));
    P(H5Sselect_valid(s));
    F(H5Sget_select_hyper_nblocks(s));
    OK(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, sr, ct, bl));
    OK(H5Sselect_hyperslab(s, H5S_SELECT_XOR, zero, sr, ct, bl));
    show_space("xor", s);
    OK(H5Sselect_hyperslab(s, H5S_SELECT_NOTB, pt, NULL, bl, NULL));
    show_space("not b", s);
    OK(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, sr, zero, bl));
    show_space("no count", s);
    OK(H5Sselect_all(s));
    OK(H5Sselect_elements(s, H5S_SELECT_SET, 1, pt));
    F(H5Sselect_elements(s, (H5S_seloper_t)77, 1, pt));
    OK(H5Soffset_simple(s, (const hssize_t[2]) {
        2, 3
    }));
    P(H5Sselect_valid(s));
    OK(H5Soffset_simple(s, (const hssize_t[2]) {
        4, 0
    }));
    P(H5Sselect_valid(s));
    P(H5Sget_select_npoints(e));
    P(H5Sget_select_npoints(n));
    P(H5Sextent_equal(e, n));
    P(H5Sis_simple(n));
    F(H5Sget_simple_extent_dims(n, NULL, NULL));
    F(H5Screate_simple(33, d, NULL));
    F(H5Screate_simple(-1, d, NULL));
    F(H5Screate((H5S_class_t)9));
    F(H5Screate_simple(1, d, &one));
    OK(H5Sclose(s));
    OK(H5Sclose(e));
    OK(H5Sclose(n));

    t = H5Tcreate(H5T_OPAQUE, 3);
    OK(H5Tset_size(t, 5));
    P(H5Tget_size(t));
    F(H5Tset_size(t, 0));
    F(H5Tset_precision(t, 5));
    F(H5Tget_array_dims2(t, b));
    F(H5Tset_order(t, H5T_ORDER_LE) < 0 ? -1 : 0);
    OK(H5Tclose(t));
    t = H5Tcopy(H5T_NATIVE_INT);
    F(H5Tset_size(t, 0));
    F(H5Tset_fields(t, 1, 2, 3, 4, 5));
    {
        size_t f[5];
        F(H5Tget_fields(t, f, f + 1, f + 2, f + 3, f + 4));
    }
    F(H5Tset_pad(t, (H5T_pad_t)7, H5T_PAD_ONE));
    OK(H5Tclose(t));
    t = H5Tcopy(H5T_IEEE_F32LE);
    F(H5Tset_fields(t, 31, 20, 8, 0, 23));
    F(H5Tset_precision(t, 20));
    OK(H5Tclose(t));
    a = H5Tenum_create(H5T_STD_I32LE);
    OK(H5Tenum_insert(a, "one", &val));
    F(H5Tset_order(a, H5T_ORDER_BE));
    OK(H5Tclose(a));

    F(H5Pcreate(H5T_NATIVE_INT));
    OK(H5Pclose(H5P_DEFAULT));
    a = H5Pcreate(H5P_DATASET_CREATE);
    c = H5Pcopy(a);
    P(H5Pequal(a, c));
    OK(H5Pset_chunk(a, 1, d));
    OK(H5Pset_chunk(c, 1, d));
    OK(H5Pset_filter(a, 300, H5Z_FLAG_OPTIONAL, 2, cd));
    OK(H5Pset_filter(c, 300, H5Z_FLAG_OPTIONAL, 2, cd));
    P(H5Pequal(a, c));
    OK(H5Pmodify_filter(c, 300, H5Z_FLAG_OPTIONAL, 1, cd));
    P(H5Pequal(a, c));
    F(H5Pset_attr_creation_order(a, H5P_CRT_ORDER_INDEXED));
    F(H5Pset_attr_phase_change(a, 3, 5));
    F(H5Pset_attr_phase_change(a, 70000, 5));
    F(H5Pset_chunk(a, 0, d));
    F(H5Pset_chunk(a, 1, zero));
    F(H5Pset_deflate(a, 10));
    OK(H5Pclose(a));
    OK(H5Pclose(c));
    nm = H5Pget_class_name(H5P_DATASET_CREATE);
    printf("class %s\n", nm);
    H5free_memory(nm);
    a = H5Pcreate(H5P_DATASET_CREATE);
    c = H5Pcreate(H5P_DATASET_CREATE);
    s = H5Screate_simple(2, d, NULL);
    OK(H5Pset_virtual(a, s, "x.h5", "d", s));
    OK(H5Pset_virtual(c, s, "x.h5", "d", s));
    P(H5Pequal(a, c));
    OK(H5Pset_virtual(c, s, "y.h5", "d", s));
    P(H5Pequal(a, c));
    OK(H5Sclose(s));
    OK(H5Pclose(a));
    OK(H5Pclose(c));
    OK(H5Eclear2(H5E_DEFAULT));
    OK(H5Eprint2(H5E_DEFAULT, NULL));
    OK(H5get_libversion(u, u + 1, u + 2));
}

int main(void) {
    quiet();
    spaces();
    types();
    lists();
    rest();
    more();
    printf("---- end\n");
    return 0;
}
