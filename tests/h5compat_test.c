/*
 * A plain HDF5 C program. Build it against libhdf5 (-DUSE_HDF5) and against
 * NeoH5; both builds must print identical output, and each must read the
 * file the other wrote.  usage: h5compat_test write|read file.h5
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef USE_HDF5
    #include <hdf5.h>
#else
    #include "neoh5_hdf5.h"
#endif

#define CK(x) do { if ((x) < 0) { printf("FAILED: %s (line %d)\n", #x, __LINE__); exit(1); } } while (0)

typedef struct {
    int id;
    double val;
    char tag[8];
    float vec[3];
} rec_t;

static hid_t rec_type(void) {
    hid_t t = H5Tcreate(H5T_COMPOUND, sizeof(rec_t));
    hsize_t three = 3;
    hid_t s8 = H5Tcopy(H5T_C_S1);
    hid_t arr = H5Tarray_create2(H5T_NATIVE_FLOAT, 1, &three);
    H5Tset_size(s8, 8);
    H5Tinsert(t, "id", HOFFSET(rec_t, id), H5T_NATIVE_INT);
    H5Tinsert(t, "val", HOFFSET(rec_t, val), H5T_NATIVE_DOUBLE);
    H5Tinsert(t, "tag", HOFFSET(rec_t, tag), s8);
    H5Tinsert(t, "vec", HOFFSET(rec_t, vec), arr);
    H5Tclose(s8);
    H5Tclose(arr);
    return t;
}

static herr_t show_link(hid_t g, const char* name, const H5L_info_t* info, void* d) {
    (void)g;
    (void)d;
    printf("  link %-12s type=%d\n", name, (int)info->type);
    return 0;
}
static herr_t show_attr(hid_t loc, const char* name, const H5A_info_t* ai, void* d) {
    (void)loc;
    (void)ai;
    (void)d;
    printf("  attr %s\n", name);
    return 0;
}
static herr_t show_obj(hid_t o, const char* name, const H5O_info_t* info, void* d) {
    (void)o;
    (void)d;
    printf("  obj %-14s type=%d nattrs=%d\n", name, (int)info->type, (int)info->num_attrs);
    return 0;
}

/* a virtual dataset of three rows, from two datasets of this file and one that is missing */
static void write_virtual(hid_t f) {
    hsize_t dims[2] = {4, 6}, one[2] = {1, 6}, start[2] = {0, 0}, six = 6, two = 2, s1 = 1;
    int row[6] = {1, 2, 3, 4, 5, 6}, fill = -5, i;
    hid_t vs = H5Screate_simple(2, dims, NULL), ss = H5Screate_simple(1, &six, NULL), p = H5Pcreate(H5P_DATASET_CREATE), d;
    const char* names[3] = {"row0", "row1", "norow"};
    CK(H5Pset_fill_value(p, H5T_NATIVE_INT, &fill));
    for (i = 0; i < 3; i++) {
        if (i < 2) {
            row[0] = 10 * i;
            CK(d = H5Dcreate2(f, names[i], H5T_NATIVE_INT, ss, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
            CK(H5Dwrite(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, H5P_DEFAULT, row));
            CK(H5Dclose(d));
        }
        start[0] = i;
        CK(H5Sselect_hyperslab(vs, H5S_SELECT_SET, start, NULL, one, NULL));
        CK(H5Pset_virtual(p, vs, ".", names[i], ss));
    }
    start[0] = 3;                               /* and two elements of the last row */
    one[1] = 1;
    {
        hsize_t stride[2] = {1, 3}, count[2] = {1, 2}, scount = 2;
        CK(H5Sselect_hyperslab(vs, H5S_SELECT_SET, start, stride, count, NULL));
        CK(H5Sselect_hyperslab(ss, H5S_SELECT_SET, &s1, &two, &scount, NULL));
    }
    CK(H5Pset_virtual(p, vs, ".", "row0", ss));
    CK(H5Sselect_all(vs));
    CK(d = H5Dcreate2(f, "virtual", H5T_NATIVE_INT, vs, H5P_DEFAULT, p, H5P_DEFAULT));
    CK(H5Dclose(d));
    H5Pclose(p);
    H5Sclose(vs);
    H5Sclose(ss);
}
static void read_virtual(hid_t f) {
    int v[4][6], i, j;
    size_t n, k;
    char name[32];
    hsize_t start[2], stride[2], count[2], block[2];
    hid_t d = H5Dopen2(f, "virtual", H5P_DEFAULT), p = H5Dget_create_plist(d), s;
    CK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, H5P_DEFAULT, v));
    for (i = 0; i < 4; i++) {
        for (j = 0; j < 6; j++) {
            printf(" %d", v[i][j]);
        }
        printf("\n");
    }
    CK(H5Pget_virtual_count(p, &n));
    printf("virtual: layout %d, %d mappings, storage %d\n", (int)H5Pget_layout(p), (int)n, (int)H5Dget_storage_size(d));
    for (k = 0; k < n; k++) {
        CK(H5Pget_virtual_filename(p, k, name, sizeof(name)));
        printf(" %s:", name);
        CK(H5Pget_virtual_dsetname(p, k, name, sizeof(name)));
        s = H5Pget_virtual_vspace(p, k);
        CK(H5Sget_regular_hyperslab(s, start, stride, count, block));
        printf("%s rows %d+%d columns %d+%dx%d of %d;", name, (int)start[0], (int)(count[0] * block[0]), (int)start[1], (int)count[1],
               (int)block[1], (int)H5Sget_select_npoints(s));
        H5Sclose(s);
        s = H5Pget_virtual_srcspace(p, k);
        printf(" source %d of rank %d\n", (int)H5Sget_select_npoints(s), H5Sget_simple_extent_ndims(s));
        H5Sclose(s);
    }
    H5Pclose(p);
    CK(H5Dclose(d));
}

static void do_write(const char* fn) {
    hid_t f = H5Fcreate(fn, H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    CK(f);
    /* 2-D chunked + compressed int dataset, written in two hyperslabs */
    hsize_t dims[2] = {6, 10}, maxd[2] = {H5S_UNLIMITED, 10}, chunk[2] = {4, 5};
    int data[6][10];
    for (int i = 0; i < 6; i++)
        for (int j = 0; j < 10; j++) {
            data[i][j] = i * 100 + j;
        }
    hid_t sp = H5Screate_simple(2, dims, maxd);
    hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
    CK(H5Pset_chunk(dcpl, 2, chunk));
    CK(H5Pset_shuffle(dcpl));
    CK(H5Pset_deflate(dcpl, 5));
    int fill = -9;
    CK(H5Pset_fill_value(dcpl, H5T_NATIVE_INT, &fill));
    hid_t lcpl = H5Pcreate(H5P_LINK_CREATE);
    CK(H5Pset_create_intermediate_group(lcpl, 1));
    hid_t d = H5Dcreate2(f, "/grp/sub/matrix", H5T_STD_I32LE, sp, lcpl, dcpl, H5P_DEFAULT);
    CK(d);
    hsize_t start[2] = {0, 0}, cnt[2] = {3, 10};
    hid_t fs = H5Dget_space(d);
    CK(H5Sselect_hyperslab(fs, H5S_SELECT_SET, start, NULL, cnt, NULL));
    hid_t ms = H5Screate_simple(2, cnt, NULL);
    CK(H5Dwrite(d, H5T_NATIVE_INT, ms, fs, H5P_DEFAULT, data));
    start[0] = 3;
    CK(H5Sselect_hyperslab(fs, H5S_SELECT_SET, start, NULL, cnt, NULL));
    CK(H5Dwrite(d, H5T_NATIVE_INT, ms, fs, H5P_DEFAULT, data[3]));
    H5Sclose(ms);
    H5Sclose(fs);
    /* extend by two rows and write the last one only */
    hsize_t nd[2] = {8, 10};
    CK(H5Dset_extent(d, nd));
    fs = H5Dget_space(d);
    hsize_t s2[2] = {7, 0}, c2[2] = {1, 10};
    CK(H5Sselect_hyperslab(fs, H5S_SELECT_SET, s2, NULL, c2, NULL));
    ms = H5Screate_simple(1, &c2[1], NULL);
    CK(H5Dwrite(d, H5T_NATIVE_INT, ms, fs, H5P_DEFAULT, data[0]));
    H5Sclose(ms);
    H5Sclose(fs);
    /* attributes on the dataset */
    hid_t as = H5Screate(H5S_SCALAR);
    hid_t a = H5Acreate2(d, "scale", H5T_IEEE_F64LE, as, H5P_DEFAULT, H5P_DEFAULT);
    double sc = 0.25;
    CK(H5Awrite(a, H5T_NATIVE_DOUBLE, &sc));
    H5Aclose(a);
    hid_t vs = H5Tcopy(H5T_C_S1);
    CK(H5Tset_size(vs, H5T_VARIABLE));
    CK(H5Tset_cset(vs, H5T_CSET_UTF8));
    a = H5Acreate2(d, "units", vs, as, H5P_DEFAULT, H5P_DEFAULT);
    const char* u = "metres";
    CK(H5Awrite(a, vs, &u));
    H5Aclose(a);
    H5Sclose(as);
    H5Dclose(d);
    H5Pclose(dcpl);
    H5Sclose(sp);

    /* compound records + a committed type */
    hid_t rt = rec_type();
    CK(H5Tcommit2(f, "rec_t", rt, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
    rec_t r[3] = {{1, 1.5, "one", {1, 2, 3}}, {2, 2.5, "two", {4, 5, 6}}, {3, 3.5, "three", {7, 8, 9}}};
    hsize_t n3 = 3;
    sp = H5Screate_simple(1, &n3, NULL);
    d = H5Dcreate2(f, "records", rt, sp, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    CK(d);
    CK(H5Dwrite(d, rt, H5S_ALL, H5S_ALL, H5P_DEFAULT, r));
    H5Dclose(d);
    /* vlen strings */
    const char* words[3] = {"alpha", "beta", "gamma-delta"};
    d = H5Dcreate2(f, "words", vs, sp, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    CK(H5Dwrite(d, vs, H5S_ALL, H5S_ALL, H5P_DEFAULT, words));
    H5Dclose(d);
    /* object references */
    hobj_ref_t refs[2];
    CK(H5Rcreate(&refs[0], f, "/grp/sub/matrix", H5R_OBJECT, -1));
    CK(H5Rcreate(&refs[1], f, "/records", H5R_OBJECT, -1));
    hsize_t n2 = 2;
    hid_t s2s = H5Screate_simple(1, &n2, NULL);
    d = H5Dcreate2(f, "refs", H5T_STD_REF_OBJ, s2s, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    CK(H5Dwrite(d, H5T_STD_REF_OBJ, H5S_ALL, H5S_ALL, H5P_DEFAULT, refs));
    H5Dclose(d);
    H5Sclose(s2s);
    H5Sclose(sp);
    H5Tclose(rt);
    H5Tclose(vs);
    /* links and an enum */
    CK(H5Lcreate_soft("/grp/sub/matrix", f, "alias", H5P_DEFAULT, H5P_DEFAULT));
    CK(H5Lcreate_hard(f, "records", f, "grp/records_again", H5P_DEFAULT, H5P_DEFAULT));
    CK(H5Lcreate_external("other.h5", "/x", f, "ext", H5P_DEFAULT, H5P_DEFAULT));
    hid_t et = H5Tenum_create(H5T_NATIVE_SHORT);
    short v0 = 0, v1 = 1, v2 = 7;
    H5Tenum_insert(et, "OFF", &v0);
    H5Tenum_insert(et, "ON", &v1);
    H5Tenum_insert(et, "AUTO", &v2);
    short ev[3] = {1, 7, 0};
    sp = H5Screate_simple(1, &n3, NULL);
    d = H5Dcreate2(f, "mode", et, sp, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    CK(H5Dwrite(d, et, H5S_ALL, H5S_ALL, H5P_DEFAULT, ev));
    H5Dclose(d);
    H5Sclose(sp);
    H5Tclose(et);
    hid_t g = H5Gopen2(f, "grp", H5P_DEFAULT);
    CK(H5Oset_comment(g, "a group comment"));
    H5Gclose(g);
    H5Pclose(lcpl);
    write_virtual(f);
    CK(H5Fclose(f));
    printf("written\n");
}

static void do_read(const char* fn) {
    hid_t f = H5Fopen(fn, H5F_ACC_RDONLY, H5P_DEFAULT);
    CK(f);
    read_virtual(f);
    hid_t d = H5Dopen2(f, "/grp/sub/matrix", H5P_DEFAULT);
    CK(d);
    hid_t sp = H5Dget_space(d);
    hsize_t dims[2], maxd[2];
    int rk = H5Sget_simple_extent_dims(sp, dims, maxd);
    printf("matrix rank=%d dims=%llux%llu max0=%s\n", rk, (unsigned long long)dims[0], (unsigned long long)dims[1],
           maxd[0] == H5S_UNLIMITED ? "unlimited" : "fixed");
    hid_t pl = H5Dget_create_plist(d);
    hsize_t ch[2];
    int nf = H5Pget_nfilters(pl);
    printf("layout=%d chunk-rank=%d", (int)H5Pget_layout(pl), H5Pget_chunk(pl, 2, ch));
    printf(" chunk=%llux%llu nfilters=%d:", (unsigned long long)ch[0], (unsigned long long)ch[1], nf);
    for (int i = 0; i < nf; i++) {
        unsigned flags, cd[4];
        size_t ncd = 4;
        char nm[64];
        printf(" %d", (int)H5Pget_filter2(pl, i, &flags, &ncd, cd, sizeof(nm), nm, NULL));
    }
    int fv = 0;
    H5Pget_fill_value(pl, H5T_NATIVE_INT, &fv);
    printf(" fill=%d\n", fv);
    H5Pclose(pl);
    int all[8][10];
    CK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, H5P_DEFAULT, all));
    for (int i = 0; i < 8; i++) {
        printf("  ");
        for (int j = 0; j < 10; j++) {
            printf("%4d", all[i][j]);
        }
        printf("\n");
    }
    /* strided hyperslab into a 2-D memory window */
    hsize_t st[2] = {1, 1}, sd[2] = {2, 3}, ct[2] = {3, 3};
    CK(H5Sselect_hyperslab(sp, H5S_SELECT_SET, st, sd, ct, NULL));
    hsize_t mdim[2] = {4, 4}, mst[2] = {1, 1};
    hid_t ms = H5Screate_simple(2, mdim, NULL);
    CK(H5Sselect_hyperslab(ms, H5S_SELECT_SET, mst, NULL, ct, NULL));
    double win[4][4];
    memset(win, 0, sizeof(win));
    CK(H5Dread(d, H5T_NATIVE_DOUBLE, ms, sp, H5P_DEFAULT, win));
    printf("window:");
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            printf(" %g", win[i][j]);
        }
    printf("\nselected=%lld\n", (long long)H5Sget_select_npoints(sp));
    /* point selection */
    hsize_t pts[3][2] = {{0, 9}, {5, 0}, {7, 3}};
    CK(H5Sselect_elements(sp, H5S_SELECT_SET, 3, &pts[0][0]));
    hsize_t three = 3;
    hid_t ms3 = H5Screate_simple(1, &three, NULL);
    long long pv[3];
    CK(H5Dread(d, H5T_NATIVE_LLONG, ms3, sp, H5P_DEFAULT, pv));
    printf("points: %lld %lld %lld\n", pv[0], pv[1], pv[2]);
    H5Sclose(ms3);
    H5Sclose(ms);
    H5Sclose(sp);
    /* attributes */
    H5Aiterate2(d, H5_INDEX_NAME, H5_ITER_INC, NULL, show_attr, NULL);
    hid_t a = H5Aopen(d, "scale", H5P_DEFAULT);
    float sc;
    CK(H5Aread(a, H5T_NATIVE_FLOAT, &sc));
    H5Aclose(a);
    a = H5Aopen_by_name(f, "/grp/sub/matrix", "units", H5P_DEFAULT, H5P_DEFAULT);
    hid_t at = H5Aget_type(a);
    char* u = NULL;
    CK(H5Aread(a, at, &u));
    printf("scale=%g units=%s varstr=%d cset=%d\n", sc, u, (int)H5Tis_variable_str(at), (int)H5Tget_cset(at));
    H5free_memory(u);
    H5Tclose(at);
    H5Aclose(a);
    printf("exists(scale)=%d exists(nope)=%d\n", (int)H5Aexists(d, "scale"), (int)H5Aexists(d, "nope"));
    H5Dclose(d);

    /* compound read with a reordered/partial memory type */
    typedef struct {
        double val;
        int id;
        char tag[4];
    } part_t;
    hid_t pt = H5Tcreate(H5T_COMPOUND, sizeof(part_t));
    hid_t s4 = H5Tcopy(H5T_C_S1);
    H5Tset_size(s4, 4);
    H5Tinsert(pt, "val", HOFFSET(part_t, val), H5T_NATIVE_DOUBLE);
    H5Tinsert(pt, "id", HOFFSET(part_t, id), H5T_NATIVE_INT);
    H5Tinsert(pt, "tag", HOFFSET(part_t, tag), s4);
    d = H5Dopen2(f, "records", H5P_DEFAULT);
    part_t pr[3];
    CK(H5Dread(d, pt, H5S_ALL, H5S_ALL, H5P_DEFAULT, pr));
    for (int i = 0; i < 3; i++) {
        printf("rec %d %g '%s'\n", pr[i].id, pr[i].val, pr[i].tag);
    }
    hid_t ft = H5Dget_type(d);
    printf("records: class=%d nmembers=%d committed=%d member2=%s\n", (int)H5Tget_class(ft), H5Tget_nmembers(ft),
           (int)H5Tcommitted(ft), "vec");
    char* mn = H5Tget_member_name(ft, 3);
    hid_t mt = H5Tget_member_type(ft, 3);
    hsize_t ad[1];
    H5Tget_array_dims2(mt, ad);
    printf("member3 %s class=%d dims=%llu\n", mn, (int)H5Tget_class(mt), (unsigned long long)ad[0]);
    H5free_memory(mn);
    H5Tclose(mt);
    H5Tclose(ft);
    H5Tclose(pt);
    H5Tclose(s4);
    H5Dclose(d);
    hid_t nt = H5Topen2(f, "rec_t", H5P_DEFAULT);
    printf("named type size=%zu committed=%d\n", H5Tget_size(nt), (int)H5Tcommitted(nt));
    H5Tclose(nt);
    /* vlen strings */
    d = H5Dopen2(f, "words", H5P_DEFAULT);
    char* w[3];
    hid_t vs = H5Tcopy(H5T_C_S1);
    H5Tset_size(vs, H5T_VARIABLE);
    CK(H5Dread(d, vs, H5S_ALL, H5S_ALL, H5P_DEFAULT, w));
    printf("words: %s %s %s\n", w[0], w[1], w[2]);
    sp = H5Dget_space(d);
    hsize_t vsz = 0;
    CK(H5Dvlen_get_buf_size(d, vs, sp, &vsz));
    printf("vlen bytes=%llu\n", (unsigned long long)vsz);
    CK(H5Dvlen_reclaim(vs, sp, H5P_DEFAULT, w));
    H5Sclose(sp);
    H5Tclose(vs);
    H5Dclose(d);
    /* references */
    d = H5Dopen2(f, "refs", H5P_DEFAULT);
    hobj_ref_t refs[2];
    CK(H5Dread(d, H5T_STD_REF_OBJ, H5S_ALL, H5S_ALL, H5P_DEFAULT, refs));
    for (int i = 0; i < 2; i++) {
        H5O_type_t ot;
        H5Rget_obj_type2(d, H5R_OBJECT, &refs[i], &ot);
        char nm[64];
        H5Rget_name(d, H5R_OBJECT, &refs[i], nm, sizeof(nm));
        hid_t o = H5Rdereference2(d, H5P_DEFAULT, H5R_OBJECT, &refs[i]);
        printf("ref%d -> %s type=%d valid=%d\n", i, nm, (int)ot, (int)H5Iis_valid(o));
        H5Oclose(o);
    }
    H5Dclose(d);
    /* enum */
    d = H5Dopen2(f, "mode", H5P_DEFAULT);
    hid_t et = H5Dget_type(d);
    short ev[3];
    CK(H5Dread(d, H5T_NATIVE_SHORT, H5S_ALL, H5S_ALL, H5P_DEFAULT, ev));
    for (int i = 0; i < 3; i++) {
        char nm[16];
        H5Tenum_nameof(et, &ev[i], nm, sizeof(nm));
        printf("mode[%d]=%d %s\n", i, ev[i], nm);
    }
    H5Tclose(et);
    H5Dclose(d);
    /* links, groups, traversal */
    H5Literate(f, H5_INDEX_NAME, H5_ITER_INC, NULL, show_link, NULL);
    H5L_info_t li;
    CK(H5Lget_info(f, "alias", &li, H5P_DEFAULT));
    char val[64];
    CK(H5Lget_val(f, "alias", val, sizeof(val), H5P_DEFAULT));
    printf("alias -> %s (type %d)\n", val, (int)li.type);
    printf("exists: %d %d %d\n", (int)H5Lexists(f, "grp", H5P_DEFAULT), (int)H5Lexists(f, "grp/sub/matrix", H5P_DEFAULT),
           (int)H5Lexists(f, "nope", H5P_DEFAULT));
    H5G_info_t gi;
    CK(H5Gget_info_by_name(f, "/grp", &gi, H5P_DEFAULT));
    printf("grp nlinks=%llu\n", (unsigned long long)gi.nlinks);
    char cm[64];
    hid_t g = H5Gopen2(f, "grp", H5P_DEFAULT);
    H5Oget_comment(g, cm, sizeof(cm));
    printf("comment=%s\n", cm);
    H5Gclose(g);
    H5Ovisit(f, H5_INDEX_NAME, H5_ITER_INC, show_obj, NULL);
    H5O_info_t oi1, oi2;
    H5Oget_info_by_name(f, "records", &oi1, H5P_DEFAULT);
    H5Oget_info_by_name(f, "grp/records_again", &oi2, H5P_DEFAULT);
    printf("hard link same object: %d\n", oi1.addr == oi2.addr);
    printf("open objects: %d\n", (int)H5Fget_obj_count(f, H5F_OBJ_ALL));
    CK(H5Fclose(f));
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s write|read file.h5\n", argv[0]);
        return 1;
    }
    if (!strcmp(argv[1], "write")) {
        do_write(argv[2]);
    } else {
        do_read(argv[2]);
    }
    return 0;
}
