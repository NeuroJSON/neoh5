/*
 * Every type that a JData file can hold, written, changed and read through the HDF5 API.
 * usage: jdtypes_test FILE [COPY.h5]: makes FILE (.pmat or .h5), and copies all of it to an HDF5 file
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "h5api.h"

#define D H5P_DEFAULT
static int bad = 0;
#define IS(x) do { if (!(x)) { printf("WRONG: %s (line %d)\n", #x, __LINE__); bad++; } } while (0)

typedef struct {
    double re, im;
} pair_t;
typedef struct {
    int id;
    signed char flag;
    const char* name;
    pair_t z;
    float v[2][3];
    short code;
    char tag[4];
} item_t;

static hid_t text_type(void) {
    hid_t t = H5Tcopy(H5T_C_S1);
    IS(H5Tset_size(t, H5T_VARIABLE) == 0 && H5Tset_cset(t, H5T_CSET_UTF8) == 0);
    return t;
}
static hid_t fixed_type(size_t n) {
    hid_t t = H5Tcopy(H5T_C_S1);
    IS(H5Tset_size(t, n) == 0);
    return t;
}
static hid_t pair_type(void) {
    hid_t t = H5Tcreate(H5T_COMPOUND, sizeof(pair_t));
    IS(H5Tinsert(t, "r", 0, H5T_NATIVE_DOUBLE) == 0 && H5Tinsert(t, "i", 8, H5T_NATIVE_DOUBLE) == 0);
    return t;
}
static hid_t enum_type(hid_t base, int n, const char* const* names, const int* codes) {
    hid_t t = H5Tenum_create(base);
    int i;
    for (i = 0; i < n; i++) {
        int c = codes[i];
        IS(H5Tconvert(H5T_NATIVE_INT, base, 1, &c, NULL, D) == 0);
        IS(H5Tenum_insert(t, names[i], &c) == 0);
    }
    return t;
}
static hid_t item_type(void) {
    const char* yes[] = {"FALSE", "TRUE"}, *col[] = {"red", "green", "blue"};
    const int b[] = {0, 1}, c[] = {-5, 10, 300};
    const hsize_t dim[2] = {2, 3};
    hid_t t = H5Tcreate(H5T_COMPOUND, sizeof(item_t));
    IS(H5Tinsert(t, "id", HOFFSET(item_t, id), H5T_NATIVE_INT) == 0);
    IS(H5Tinsert(t, "flag", HOFFSET(item_t, flag), enum_type(H5T_NATIVE_SCHAR, 2, yes, b)) == 0);
    IS(H5Tinsert(t, "name", HOFFSET(item_t, name), text_type()) == 0);
    IS(H5Tinsert(t, "z", HOFFSET(item_t, z), pair_type()) == 0);
    IS(H5Tinsert(t, "v", HOFFSET(item_t, v), H5Tarray_create2(H5T_NATIVE_FLOAT, 2, dim)) == 0);
    IS(H5Tinsert(t, "code", HOFFSET(item_t, code), enum_type(H5T_NATIVE_SHORT, 3, col, c)) == 0);
    IS(H5Tinsert(t, "tag", HOFFSET(item_t, tag), fixed_type(4)) == 0);
    return t;
}

/* a dataset, chunked when ck is given, growing when it may */
static void put(hid_t f, const char* name, hid_t ft, hid_t mt, int r, const hsize_t* dim, const hsize_t* ck, int level, int grows, const void* fill,
                const void* v) {
    hsize_t top[3];
    hid_t p = H5Pcreate(H5P_DATASET_CREATE), s, d;
    int i;
    for (i = 0; i < r; i++) {
        top[i] = i || !grows ? dim[i] : H5S_UNLIMITED;
    }
    s = r < 0 ? H5Screate(H5S_NULL) : r ? H5Screate_simple(r, dim, top) : H5Screate(H5S_SCALAR);
    if (ck) {
        IS(H5Pset_chunk(p, r, ck) == 0);
    }
    if (level > 0) {
        IS(H5Pset_shuffle(p) == 0 && H5Pset_deflate(p, (unsigned)level) == 0);
    } else if (level < 0) {
        IS(H5Pset_layout(p, H5D_COMPACT) == 0);
    }
    if (fill) {
        IS(H5Pset_fill_value(p, mt, fill) == 0);
    }
    d = H5Dcreate2(f, name, ft, s, D, p, D);
    IS(d >= 0);
    if (v) {
        IS(H5Dwrite(d, mt, H5S_ALL, H5S_ALL, D, v) == 0);
    }
    H5Dclose(d);
    H5Sclose(s);
    H5Pclose(p);
}
static void attr(hid_t f, const char* at, const char* name, hid_t ft, hid_t mt, int r, const hsize_t* dim, const void* v) {
    hid_t o = H5Oopen(f, at, D), s = r ? H5Screate_simple(r, dim, NULL) : H5Screate(H5S_SCALAR), a = H5Acreate2(o, name, ft, s, D, D);
    IS(a >= 0 && H5Awrite(a, mt, v) == 0);
    H5Aclose(a);
    H5Sclose(s);
    H5Oclose(o);
}

static void make(const char* file, int doc) {
    const hsize_t n3[1] = {3}, n23[2] = {2, 3}, n6[1] = {6}, n234[3] = {2, 3, 4}, c2[1] = {2}, c22[2] = {2, 2}, n45[2] = {4, 5}, one[1] = {1}, none[2] = {0, 3};
    const char* yes[] = {"FALSE", "TRUE"}, *col[] = {"red", "green", "blue"}, *mode[] = {"off", "on"};
    const int b[] = {0, 1}, c123[] = {1, 2, 3}, cneg[] = {-5, 10, 300}, c12[] = {1, 2};
    int num[24], i;
    signed char flags[6] = {0, 1, 1, 0, 1, 0};
    short codes[6] = {-5, 300, 10, 10, -5, 300};
    int plain[6] = {1, 3, 2, 2, 1, 3};
    unsigned char uc[6] = {2, 1, 2, 2, 1, 1};
    const char* words[6] = {"one", "", "h\xc3\xa9llo", "one", "a longer text than the others", "x"};
    char fixed[6][4] = {"ab", "c", "defg", "", "h", "ij"};
    pair_t z[20], fz = {1.5, -2};
    item_t it[3];
    hvl_t l[3];
    double dv[3] = {1, 2, 3};
    const double x = 2.5;
    hid_t f = H5Fcreate(file, H5F_ACC_TRUNC, D, D), g, tx = text_type(), fs = fixed_type(4), pt = pair_type(), ty = item_type(), il = H5Tvlen_create(H5T_NATIVE_INT);
    hid_t tb = enum_type(H5T_NATIVE_SCHAR, 2, yes, b), t3 = enum_type(H5T_NATIVE_INT, 3, col, c123), tn = enum_type(H5T_NATIVE_SHORT, 3, col, cneg);
    hid_t tu = enum_type(H5T_NATIVE_UCHAR, 2, mode, c12), te = enum_type(H5T_STD_I16BE, 3, col, cneg), ta, tc = H5Tcopy(tx), t, s, a;
    IS(f >= 0);
    for (i = 0; i < 24; i++) {
        num[i] = i * i - 50;
        z[i % 20].re = i, z[i % 20].im = -i;
    }
    memset(it, 0, sizeof(it));
    for (i = 0; i < 3; i++) {
        int k;
        it[i].id = 10 + i, it[i].flag = (signed char)(i & 1), it[i].name = words[2 * i], it[i].z = z[i + 1], it[i].code = codes[i];
        strcpy(it[i].tag, i ? "ab" : "xyz");
        for (k = 0; k < 6; k++) {
            it[i].v[k / 3][k % 3] = (float)(k + i) / 2;
        }
        l[i].len = (size_t)(i == 1 ? 0 : i + 1), l[i].p = num + i;
    }
    put(f, "null", H5T_NATIVE_INT, H5T_NATIVE_INT, -1, NULL, NULL, 0, 0, NULL, NULL);
    put(f, "no elements", H5T_NATIVE_INT, H5T_NATIVE_INT, 2, none, NULL, 0, 0, NULL, NULL);
    put(f, "flag", tb, tb, 1, n6, NULL, 0, 0, NULL, flags);
    put(f, "flag one", tb, tb, 0, NULL, NULL, 0, 0, NULL, flags + 1);
    put(f, "flag tiles", tb, tb, 2, n23, c22, 4, 1, NULL, flags);
    put(f, "color", t3, t3, 2, n23, NULL, 0, 0, NULL, plain);
    put(f, "color one", t3, t3, 0, NULL, NULL, 0, 0, NULL, plain + 1);
    put(f, "color tiles", t3, t3, 1, n6, c2, 4, 1, NULL, plain);
    put(f, "codes", tn, tn, 1, n6, NULL, 0, 0, NULL, codes);
    put(f, "codes big", te, tn, 1, n6, NULL, 0, 0, NULL, codes);
    put(f, "mode", tu, tu, 1, n6, NULL, -1, 0, NULL, uc);
    put(f, "words", tx, tx, 1, n6, NULL, 0, 0, NULL, words);
    put(f, "words 2D", tx, tx, 2, n23, NULL, 0, 0, NULL, words);
    put(f, "words grow", tx, tx, 1, n6, c2, 0, 1, NULL, words);
    put(f, "word", tx, tx, 0, NULL, NULL, 0, 0, NULL, words + 2);
    put(f, "fixed", fs, fs, 1, n6, NULL, 0, 0, NULL, fixed);
    put(f, "fixed 2D", fs, fs, 2, n23, NULL, 0, 0, NULL, fixed);
    put(f, "fixed one", fs, fs, 0, NULL, NULL, 0, 0, NULL, fixed[2]);
    put(f, "pairs", pt, pt, 2, n45, NULL, 0, 0, NULL, z);
    put(f, "pairs row", pt, pt, 1, n6, c2, 4, 0, NULL, z);
    put(f, "pairs tiles", pt, pt, 2, n45, c22, 4, 1, &fz, z);
    put(f, "pairs raw", pt, pt, 2, n45, c22, 0, 0, &fz, NULL);
    put(f, "pair", pt, pt, 0, NULL, NULL, 0, 0, NULL, z + 3);
    put(f, "items", ty, ty, 1, n3, NULL, 0, 0, NULL, it);
    put(f, "item", ty, ty, 0, NULL, NULL, 0, 0, NULL, it + 1);
    put(f, "items grow", ty, ty, 1, n3, c2, 4, 1, NULL, it);
    put(f, "unwritten", H5T_NATIVE_INT, H5T_NATIVE_INT, 2, n45, NULL, 0, 0, num, NULL);
    put(f, "compact", H5T_STD_I16BE, H5T_NATIVE_INT, 3, n234, NULL, -1, 0, NULL, num);
    put(f, "lists", il, il, 1, n3, NULL, 0, 0, NULL, l);
    ta = H5Tarray_create2(H5T_NATIVE_INT, 1, n3);
    put(f, "rows", ta, ta, 1, c2, NULL, 0, 0, NULL, num);
    H5Tclose(ta);
    ta = H5Tarray_create2(tx, 1, n3);
    put(f, "rows of words", ta, ta, 1, c2, NULL, 0, 0, NULL, words);
    H5Tclose(ta);
    put(f, "a%b.c", H5T_NATIVE_DOUBLE, H5T_NATIVE_DOUBLE, 1, n3, NULL, 0, 0, NULL, dv);
    g = H5Gcreate2(f, "group", D, D, D);
    attr(f, "group", "flag", tb, tb, 1, n6, flags);
    attr(f, "group", "codes", tn, tn, 2, n23, codes);
    attr(f, "group", "words", tx, tx, 2, n23, words);
    attr(f, "group", "word", tx, tx, 0, NULL, words);
    attr(f, "group", "fixed", fs, fs, 1, n3, fixed);
    attr(f, "group", "items", ty, ty, 1, n3, it);
    attr(f, "group", "item", ty, ty, 0, NULL, it);
    attr(f, "group", "pairs", pt, pt, 1, n3, z);
    attr(f, "group", "one", H5T_NATIVE_INT, H5T_NATIVE_INT, 1, one, num);
    attr(f, "group", "lists", il, il, 1, n3, l);
    H5Gclose(g);
    IS(H5Fclose(f) == 0);

    /* and now changes: attributes turn plain values into annotated ones */
    {
        const char* all[] = {"flag", "flag one", "flag tiles", "color", "color one", "color tiles", "codes", "words", "words 2D", "words grow", "word", "fixed",
                             "fixed one", "pairs", "pair", "items", "item", "items grow", "compact", "rows", "no elements", "a%b.c", "/"
                            };
        const hsize_t st[2] = {1, 1}, ct[2] = {1, 2}, grown[2] = {8, 5}, five[1] = {5}, eight[1] = {8};
        hid_t m, d;
        f = H5Fopen(file, H5F_ACC_RDWR, D);
        IS(f >= 0);
        for (i = 0; i < (int)(sizeof(all) / sizeof(*all)); i++) {
            attr(f, all[i], "unit", tx, tx, 0, NULL, words + i % 6);
            attr(f, all[i], "scale", H5T_IEEE_F32LE, H5T_NATIVE_DOUBLE, 0, NULL, &x);
        }
        IS(H5Fflush(f, H5F_SCOPE_GLOBAL) == 0);
        m = H5Screate_simple(2, ct, NULL);
        d = H5Dopen2(f, "pairs tiles", D);
        s = H5Dget_space(d);
        IS(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, NULL, ct, NULL) == 0 && H5Dwrite(d, pt, m, s, D, z + 7) == 0);
        IS(H5Dset_extent(d, grown) == 0);
        H5Sclose(s);
        H5Dclose(d);
        d = H5Dopen2(f, "pairs raw", D);
        s = H5Dget_space(d);
        IS(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, NULL, ct, NULL) == 0 && H5Dwrite(d, pt, m, s, D, z + 7) == 0);
        H5Sclose(s);
        H5Dclose(d);
        d = H5Dopen2(f, "color", D);
        s = H5Dget_space(d);
        IS(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, NULL, ct, NULL) == 0 && H5Dwrite(d, t3, m, s, D, plain) == 0);
        H5Sclose(s);
        H5Dclose(d);
        d = H5Dopen2(f, "words grow", D);
        IS(H5Dset_extent(d, eight) == 0);
        H5Dclose(d);
        d = H5Dopen2(f, "items grow", D);
        IS(H5Dset_extent(d, five) == 0);
        H5Dclose(d);
        d = H5Dopen2(f, "items", D);
        it[0].name = "changed";
        IS(H5Dwrite(d, ty, H5S_ALL, H5S_ALL, D, it) == 0);
        H5Dclose(d);
        d = H5Dopen2(f, "words", D);
        words[3] = "changed";
        IS(H5Dwrite(d, tx, H5S_ALL, H5S_ALL, D, words) == 0);
        H5Dclose(d);
        IS(H5Adelete_by_name(f, "color", "unit", D) == 0 && H5Adelete_by_name(f, "color", "scale", D) == 0);
        H5Sclose(m);

        if (doc) {                              /* what has no form there is refused, and nothing else is lost */
            const hsize_t n[2] = {1, 3};
            t = H5Tcreate(H5T_OPAQUE, 4);
            s = H5Screate_simple(1, n3, NULL);
            IS(H5Dcreate2(f, "opaque", t, s, D, D, D) < 0);
            IS(H5Dcreate2(f, "bits", H5T_STD_B8LE, s, D, D, D) < 0);
            IS(H5Dcreate2(f, "reference", H5T_STD_REF_OBJ, s, D, D, D) < 0);
            H5Tclose(t);
            t = H5Tcreate(H5T_COMPOUND, 16);
            IS(H5Tinsert(t, "list", 0, il) == 0 && H5Dcreate2(f, "records with lists", t, s, D, D, D) < 0);
            H5Tclose(t);
            t = H5Tarray_create2(il, 1, n3);
            IS(H5Dcreate2(f, "arrays of lists", t, s, D, D, D) < 0);
            H5Tclose(t);
            t = H5Tvlen_create(tx);
            IS(H5Dcreate2(f, "lists of words", t, s, D, D, D) < 0);
            H5Tclose(t);
            t = H5Tcopy(H5T_NATIVE_INT);
            IS(H5Tset_precision(t, 9) == 0);
            H5Tclose(t);
            d = H5Dopen2(f, "lists", D);
            IS(H5Acreate2(d, "unit", tx, s, D, D) < 0);
            H5Dclose(d);
            H5Sclose(s);
            s = H5Screate_simple(2, n, NULL);
            IS(H5Acreate2(f, "lists", il, s, D, D) < 0);
            H5Sclose(s);
        }
        IS(H5Fclose(f) == 0);
    }
    f = H5Fopen(file, H5F_ACC_RDONLY, D);
    a = H5Aopen_by_name(f, "group", "codes", D, D);
    IS(H5Aread(a, tn, codes) == 0 && codes[1] == 300 && codes[4] == -5);
    H5Aclose(a);
    H5Fclose(f);
    H5Tclose(tc);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        return 2;
    }
    H5Eset_auto2(H5E_DEFAULT, NULL, NULL);
    make(argv[1], argc > 2);
    if (argc > 2) {
        hid_t f = H5Fopen(argv[1], H5F_ACC_RDONLY, D), g = H5Fcreate(argv[2], H5F_ACC_TRUNC, D, D);
        IS(H5Ocopy(f, "/", g, "c", D, D) == 0);
        H5Fclose(f);
        IS(H5Fclose(g) == 0);
    }
    printf("%d wrong\n", bad);
    return bad ? 1 : 0;
}
