/*
 * Files, groups, links, attributes, datasets, object copies, references and dimension scales:
 * the part of the HDF5 API that works on a file. See h5api.h. Writes its files in the current
 * directory.
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "h5api.h"

#define BAD ((hid_t)0x7777777)
#define D H5P_DEFAULT

static herr_t on_link(hid_t g, const char* name, const H5L_info_t* i, void* d) {
    (void)g;
    printf(" %s(%d,%d:%d)", name, (int)i->type, (int)i->corder_valid, (int)i->corder);
    return d && !strcmp((const char*)d, name) ? 3 : 0;
}
static herr_t on_object(hid_t g, const char* name, const H5O_info_t* i, void* d) {
    (void)g;
    /* how often a type is used depends on how a library copies it */
    printf(" %s(%d,%d,%d)", name, (int)i->type, i->type == H5O_TYPE_NAMED_DATATYPE ? 0 : (int)i->rc, (int)i->num_attrs);
    return d && !strcmp((const char*)d, name) ? 4 : 0;
}
static herr_t on_attr(hid_t g, const char* name, const H5A_info_t* i, void* d) {
    (void)g;
    printf(" %s(%d:%d,%d,%d)", name, (int)i->corder_valid, (int)i->corder, (int)i->cset, (int)i->data_size);
    return d && !strcmp((const char*)d, name) ? 5 : 0;
}
static herr_t on_attr1(hid_t g, const char* name, void* d) {
    (void)g;
    (void)d;
    printf(" %s", name);
    return 0;
}
static herr_t on_group1(hid_t g, const char* name, void* d) {
    (void)g;
    printf(" %s", name);
    return d && !strcmp((const char*)d, name) ? 6 : 0;
}

static void show_name(hid_t id) {
    char b[100] = "";
    const ssize_t n = H5Iget_name(id, b, sizeof(b));
    printf("name '%s' %d\n", b, (int)n);
}

static void put_attr(hid_t o, const char* name, int v) {
    hid_t s = H5Screate(H5S_SCALAR), a = H5Acreate2(o, name, H5T_NATIVE_INT, s, D, D);
    OK(a);
    OK(H5Awrite(a, H5T_NATIVE_INT, &v));
    OK(H5Aclose(a));
    OK(H5Sclose(s));
}

static void put_data(hid_t f, const char* name, int n) {
    hsize_t d = n;
    int v[64], i;
    hid_t s = H5Screate_simple(1, &d, NULL), x = H5Dcreate2(f, name, H5T_NATIVE_INT, s, D, D, D);
    OK(x);
    for (i = 0; i < n; i++) {
        v[i] = i;
    }
    OK(H5Dwrite(x, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, v));
    OK(H5Dclose(x));
    OK(H5Sclose(s));
}

static void files(void) {
    hid_t f, g, p, q, ids[10];
    unsigned i, a, b;
    unsigned long no1, no2;
    hsize_t n;
    char name[100];
    FILE* fp;
    printf("---- files\n");
    p = H5Pcreate(H5P_FILE_CREATE);
    OK(H5Pset_userblock(p, 512));
    OK(f = H5Fcreate("files.h5", H5F_ACC_TRUNC, p, D));
    OK(H5Pclose(p));
    put_data(f, "x", 5);
    OK(H5Fflush(f, H5F_SCOPE_GLOBAL));
    P(H5Fget_name(f, name, sizeof(name)));
    printf("file '%s'\n", name);
    OK(H5Fget_intent(f, &i));
    P(i == H5F_ACC_RDWR);
    OK(H5Fget_filesize(f, &n));
    P(n > 512);
    P(H5Fget_freespace(f) >= 0);
    OK(g = H5Freopen(f));
    OK(H5Fget_fileno(f, &no1));
    OK(H5Fget_fileno(g, &no2));
    P(no1 == no2);
    P(H5Fget_obj_count(f, H5F_OBJ_FILE));
    OK(H5Fclose(g));
    OK(g = H5Gopen1(f, "/"));
    OK(p = H5Dopen1(f, "x"));
    P(H5Fget_obj_count(f, H5F_OBJ_GROUP));
    P(H5Fget_obj_count(f, H5F_OBJ_DATASET));
    P(H5Fget_obj_count(f, H5F_OBJ_ATTR | H5F_OBJ_DATATYPE));
    P(H5Fget_obj_ids(f, H5F_OBJ_DATASET, 10, ids));
    P(ids[0] == p);
    q = H5Iget_file_id(p);
    P(H5Iget_type(q));
    OK(H5Fclose(q));
    OK(H5Dclose(p));
    OK(H5Gclose(g));
    OK(q = H5Fget_access_plist(f));
    OK(H5Pclose(q));
    OK(q = H5Fget_create_plist(f));
    OK(H5Pget_userblock(q, &n));
    P(n);
    OK(H5Pget_sym_k(q, &a, &b));
    printf("group k %u %u\n", a, b);
    OK(H5Pclose(q));
    OK(H5Fclear_elink_file_cache(f));
    OK(H5Fclose(f));
    P(H5Fis_hdf5("files.h5"));
    P(H5Fis_accessible("files.h5", D));
    F(H5Fis_hdf5("nothing.h5"));
    fp = fopen("plain.txt", "w");
    fprintf(fp, "this is not an HDF5 file, but it is long enough to hold a signature\n");
    fclose(fp);
    P(H5Fis_hdf5("plain.txt"));
    F(H5Fopen("plain.txt", H5F_ACC_RDONLY, D));
    F(H5Fopen("nothing.h5", H5F_ACC_RDONLY, D));
    F(H5Fcreate("files.h5", H5F_ACC_EXCL, D, D));
    F(H5Fcreate("no/such/folder.h5", H5F_ACC_TRUNC, D, D));
    OK(f = H5Fopen("files.h5", H5F_ACC_RDONLY, D));
    OK(H5Fget_intent(f, &i));
    P(i == H5F_ACC_RDONLY);
    F(H5Fcreate("files.h5", H5F_ACC_TRUNC, D, D));
    F(H5Gcreate2(f, "g", D, D, D));
    F(H5Gcreate_anon(f, D, D));
    F(H5Ldelete(f, "x", D));
    F(H5Lcreate_soft("x", f, "y", D, D));
    F(H5Oset_comment_by_name(f, "x", "no", D));
    OK(p = H5Dopen2(f, "x", D));
    q = H5Screate(H5S_SCALAR);
    F(H5Acreate2(p, "a", H5T_NATIVE_INT, q, D, D));
    F(H5Dcreate2(f, "z", H5T_NATIVE_INT, q, D, D, D));
    F(H5Dwrite(p, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, &i));
    F(H5Oincr_refcount(p));
    F(H5Adelete(p, "a"));
    OK(H5Sclose(q));
    OK(H5Dclose(p));
    F(H5Fget_name(BAD, name, sizeof(name)));
    F(H5Fclose(f));
    F(H5Fclose(f));
}

static void links(hid_t f) {
    hid_t g, h, p, lc;
    H5L_info_t li;
    H5G_info_t gi;
    H5G_stat_t st;
    H5O_info_t oi;
    hsize_t n, at;
    int i, idx;
    unsigned flags;
    char buf[100];
    const char* file, *obj;
    printf("---- groups and links\n");
    p = H5Pcreate(H5P_GROUP_CREATE);
    OK(H5Pset_link_creation_order(p, H5P_CRT_ORDER_TRACKED | H5P_CRT_ORDER_INDEXED));
    OK(H5Pset_attr_creation_order(p, H5P_CRT_ORDER_TRACKED));
    OK(g = H5Gcreate2(f, "g", D, p, D));
    OK(H5Pclose(p));
    OK(p = H5Gget_create_plist(g));
    OK(H5Pget_link_creation_order(p, &flags));
    P(flags);
    OK(H5Pget_attr_creation_order(p, &flags));
    P(flags);
    OK(H5Pclose(p));
    show_name(g);
    put_data(g, "zebra", 3);
    OK(h = H5Gcreate1(g, "middle", 0));
    put_data(h, "inner", 2);
    put_attr(h, "on middle", 1);
    OK(H5Gclose(h));
    OK(H5Lcreate_soft("zebra", g, "ant", D, D));
    OK(H5Lcreate_external("other.h5", "/there", g, "far", D, D));
    OK(H5Lcreate_hard(g, "zebra", H5L_SAME_LOC, "horse", D, D));
    OK(h = H5Tcopy(H5T_NATIVE_INT));
    OK(H5Tcommit1(g, "kind", h));
    OK(H5Tclose(h));
    F(H5Gcreate2(f, "g", D, D, D));
    F(H5Gcreate2(f, "no/such/parent", D, D, D));
    F(H5Gcreate2(f, "", D, D, D));
    F(H5Gopen2(f, "nothing", D));
    F(H5Gopen2(f, "g/zebra", D));
    F(H5Dopen2(f, "g", D));
    F(H5Topen2(f, "g", D));
    F(H5Lcreate_hard(f, "nothing", f, "x", D, D));
    F(H5Lcreate_soft("x", f, "g", D, D));

    for (i = 0; i < 4; i++) {
        const H5_index_t by = i & 1 ? H5_INDEX_CRT_ORDER : H5_INDEX_NAME;
        const H5_iter_order_t way = i & 2 ? H5_ITER_DEC : H5_ITER_INC;
        printf("links by %d %d:", (int)by, (int)way);
        OK(H5Literate(g, by, way, NULL, on_link, NULL));
        printf("\n   second:");
        OK(H5Lget_info_by_idx(f, "g", by, way, 1, &li, D));
        P(H5Lget_name_by_idx(f, "g", by, way, 1, buf, sizeof(buf), D));
        printf("   %s %d\n", buf, (int)li.type);
        OK(H5Gget_info_by_idx(f, "/", H5_INDEX_NAME, H5_ITER_INC, 0, &gi, D));
        OK(H5Oget_info_by_idx(g, ".", by, way, 5 * (i < 2), &oi, D));
        P(oi.type);
        printf("all below by %d %d:", (int)by, (int)way);
        if (by == H5_INDEX_NAME) {
            OK(H5Lvisit(g, by, way, on_link, NULL));
            printf("\nby name:");
            OK(H5Lvisit_by_name(f, "g", by, way, on_link, NULL, D));
            printf("\nobjects:");
            OK(H5Ovisit(g, by, way, on_object, NULL));
            printf("\nby name:");
            OK(H5Ovisit_by_name(f, "g", by, way, on_object, NULL, D));
        }
        printf("\n");
    }
    at = 2;
    P(H5Literate_by_name(f, "g", H5_INDEX_NAME, H5_ITER_INC, &at, on_link, (void*)"horse", D));
    P(at);
    P(H5Lvisit(g, H5_INDEX_NAME, H5_ITER_INC, on_link, (void*)"middle/inner"));
    P(H5Ovisit(g, H5_INDEX_NAME, H5_ITER_INC, on_object, (void*)"middle/inner"));
    P(H5Ovisit(g, H5_INDEX_NAME, H5_ITER_INC, on_object, (void*)"."));
    F(H5Literate_by_name(f, "nothing", H5_INDEX_NAME, H5_ITER_INC, NULL, on_link, NULL, D));
    F(H5Lvisit_by_name(f, "nothing", H5_INDEX_NAME, H5_ITER_INC, on_link, NULL, D));
    F(H5Ovisit_by_name(f, "nothing", H5_INDEX_NAME, H5_ITER_INC, on_object, NULL, D));
    OK(h = H5Dopen2(g, "zebra", D));
    P(H5Ovisit(h, H5_INDEX_NAME, H5_ITER_INC, on_object, NULL));
    OK(H5Dclose(h));

    /* link values */
    OK(H5Lget_val(g, "ant", buf, sizeof(buf), D));
    printf("ant -> %s\n", buf);
    OK(H5Lget_info(g, "far", &li, D));
    P(li.u.val_size);
    OK(H5Lget_val(g, "far", buf, sizeof(buf), D));
    OK(H5Lunpack_elink_val(buf, li.u.val_size, &flags, &file, &obj));
    printf("far -> %s : %s (%u)\n", file, obj, flags);
    F(H5Lunpack_elink_val(buf, 1, &flags, &file, &obj));
    OK(H5Lget_val_by_idx(f, "g", H5_INDEX_NAME, H5_ITER_INC, 0, buf, sizeof(buf), D));
    printf("the first -> %s\n", buf);
    F(H5Lget_val_by_idx(f, "g", H5_INDEX_NAME, H5_ITER_INC, 2, buf, sizeof(buf), D));
    F(H5Lget_val(g, "zebra", buf, sizeof(buf), D));
    F(H5Lget_val(g, "nothing", buf, sizeof(buf), D));
    F(H5Lget_info(g, "nothing", &li, D));
    F(H5Lget_info_by_idx(f, "g", H5_INDEX_NAME, H5_ITER_INC, 99, &li, D));
    F(H5Lget_name_by_idx(f, "g", H5_INDEX_NAME, H5_ITER_INC, 99, buf, sizeof(buf), D));
    F(H5Lget_val_by_idx(f, "g", H5_INDEX_NAME, H5_ITER_INC, 99, buf, sizeof(buf), D));
    F(H5Ldelete_by_idx(f, "g", H5_INDEX_NAME, H5_ITER_INC, 99, D));
    F(H5Gget_info_by_idx(f, "g", H5_INDEX_NAME, H5_ITER_INC, 99, &gi, D));
    F(H5Oget_info_by_idx(f, "g", H5_INDEX_NAME, H5_ITER_INC, 99, &oi, D));
    F(H5Oopen_by_idx(f, "g", H5_INDEX_NAME, H5_ITER_INC, 99, D));
    P(H5Lexists(f, "/", D));
    P(H5Lexists(f, "g/ant", D));
    P(H5Lexists(f, "g/./middle/", D));
    P(H5Lis_registered(H5L_TYPE_EXTERNAL));
    P(H5Lis_registered(H5L_TYPE_MAX));

    /* the older calls */
    OK(H5Gget_num_objs(g, &n));
    P(n);
    for (i = 0; i < (int)n; i++) {
        OK(H5Gget_objname_by_idx(g, i, buf, sizeof(buf)));
        printf(" %s:%d", buf, (int)H5Gget_objtype_by_idx(g, i));
    }
    printf("\n");
    F(H5Gget_objname_by_idx(g, 99, buf, sizeof(buf)));
    F(H5Gget_objtype_by_idx(g, 99));
    OK(H5Gget_objinfo(f, "g/ant", 0, &st));
    printf("ant %d %d\n", (int)st.type, (int)st.linklen);
    OK(H5Gget_objinfo(f, "g/ant", 1, &st));
    printf("followed %d %d\n", (int)st.type, (int)st.nlink);
    OK(H5Gget_objinfo(f, "g/kind", 1, &st));
    P(st.type);
    OK(H5Gget_objinfo(f, "g", 1, NULL));
    F(H5Gget_objinfo(f, "nothing", 1, &st));
    idx = 1;
    P(H5Giterate(f, "g", &idx, on_group1, (void*)"kind"));
    P(idx);
    P(H5Giterate(f, "g", NULL, on_group1, NULL));
    F(H5Giterate(f, "nothing", NULL, on_group1, NULL));
    OK(H5Glink(g, H5L_TYPE_HARD, "zebra", "l1"));
    OK(H5Glink(g, H5L_TYPE_SOFT, "zebra", "l2"));
    OK(H5Glink2(f, "g/zebra", H5L_TYPE_HARD, g, "l3"));
    OK(H5Glink2(f, "g/zebra", H5L_TYPE_SOFT, g, "l4"));
    OK(H5Gget_linkval(g, "l4", sizeof(buf), buf));
    printf("l4 -> %s\n", buf);
    OK(H5Gmove(g, "l1", "m1"));
    OK(H5Gmove2(f, "g/l3", g, "m3"));
    OK(H5Gunlink(g, "m1"));
    OK(H5Gset_comment(f, "g", "said"));
    P(H5Gget_comment(f, "g", sizeof(buf), buf));
    printf("comment %s\n", buf);
    OK(H5Oset_comment(g, NULL));
    P(H5Oget_comment(g, buf, sizeof(buf)));

    /* the newer ones */
    OK(H5Lmove(f, "g/m3", f, "moved", D, D));
    OK(H5Lcopy(f, "moved", g, "copied", D, D));
    OK(H5Lcopy(g, "l2", H5L_SAME_LOC, "l2again", D, D));
    F(H5Lmove(f, "nothing", f, "x", D, D));
    F(H5Lmove(f, "moved", f, "g", D, D));
    P(H5Lexists(f, "moved", D));
    lc = H5Pcreate(H5P_LINK_CREATE);
    OK(H5Pset_create_intermediate_group(lc, 1));
    OK(H5Pset_char_encoding(lc, H5T_CSET_UTF8));
    OK(H5Lcopy(f, "moved", f, "deep/er/one", lc, D));
    OK(H5Lget_info(f, "deep/er/one", &li, D));
    P(li.cset);
    OK(H5Pclose(lc));
    OK(H5Ldelete(f, "moved", D));
    F(H5Ldelete(f, "moved", D));
    OK(H5Ldelete_by_idx(f, "g", H5_INDEX_CRT_ORDER, H5_ITER_DEC, 0, D));
    printf("left:");
    OK(H5Literate(g, H5_INDEX_CRT_ORDER, H5_ITER_INC, NULL, on_link, NULL));
    printf("\n");
    OK(H5Gget_info(g, &gi));
    P(gi.nlinks);
    P(gi.max_corder);
    printf("untracked:");
    F(H5Literate(f, H5_INDEX_CRT_ORDER, H5_ITER_INC, NULL, on_link, NULL));
    OK(H5Gflush(g));
    OK(H5Grefresh(g));
    OK(H5Gclose(g));
    OK(g = H5Gcreate_anon(f, D, D));
    OK(H5Olink(g, f, "was anonymous", D, D));
    OK(H5Gclose(g));
    F(H5Fmount(f, "g", BAD, D));
    F(H5Funmount(f, "g"));
}

static void attributes(hid_t f) {
    hid_t g, a, s, t, p;
    H5A_info_t ai;
    hsize_t at = 1, two = 2, none = 0;
    unsigned i1 = 1;
    int i, v[2] = {5, 6}, back[2] = {0, 0}, over;
    double dv[2];
    char buf[40];
    const char* strs[2] = {"one", NULL};
    char* sb[2];
    static char big[70000];
    printf("---- attributes\n");
    p = H5Pcreate(H5P_GROUP_CREATE);
    OK(H5Pset_attr_creation_order(p, H5P_CRT_ORDER_TRACKED | H5P_CRT_ORDER_INDEXED));
    for (over = 0; over < 3; over++) {
        OK(g = H5Gcreate2(f, over ? (over > 1 ? "ua" : "ta") : "oa", D, over == 2 ? D : p, D));
        put_attr(g, "zz", 1);
        put_attr(g, "mm", 2);
        put_attr(g, "aa", 3);
        if (over == 1) {                        /* too large for the object header */
            hsize_t n = sizeof(big);
            s = H5Screate_simple(1, &n, NULL);
            OK(a = H5Acreate2(g, "large", H5T_NATIVE_CHAR, s, D, D));
            OK(H5Awrite(a, H5T_NATIVE_CHAR, big));
            OK(H5Aclose(a));
            OK(H5Sclose(s));
            OK(H5Gflush(g));
        }
        for (i = 0; i < 4; i++) {
            const H5_index_t by = i & 1 ? H5_INDEX_CRT_ORDER : H5_INDEX_NAME;
            const H5_iter_order_t way = i & 2 ? H5_ITER_DEC : H5_ITER_INC;
            if (over == 2 && i & 1) {
                continue;
            }
            printf("attributes by %d %d:", (int)by, (int)way);
            OK(H5Aiterate2(g, by, way, NULL, on_attr, NULL));
            OK(a = H5Aopen_by_idx(f, over ? (over > 1 ? "ua" : "ta") : "oa", by, way, 0, D, D));
            P(H5Aget_name(a, sizeof(buf), buf));
            printf("  first is %s", buf);
            OK(H5Aclose(a));
            P(H5Aget_name_by_idx(g, ".", by, way, 1, buf, sizeof(buf), D));
            OK(H5Aget_info_by_idx(g, ".", by, way, 1, &ai, D));
            printf("  second is %s %d\n", buf, (int)ai.data_size);
        }
        OK(H5Gclose(g));
    }
    OK(H5Pclose(p));
    OK(g = H5Gopen2(f, "oa", D));
    at = 1;
    P(H5Aiterate_by_name(f, "oa", H5_INDEX_NAME, H5_ITER_INC, &at, on_attr, (void*)"mm", D));
    P(at);
    P(H5Aiterate1(g, &i1, on_attr1, NULL));
    P(i1);
    P(H5Aget_num_attrs(g));
    F(H5Aiterate_by_name(f, "nothing", H5_INDEX_NAME, H5_ITER_INC, NULL, on_attr, NULL, D));
    F(H5Aopen_by_idx(g, ".", H5_INDEX_NAME, H5_ITER_INC, 9, D, D));
    F(H5Aget_name_by_idx(g, ".", H5_INDEX_NAME, H5_ITER_INC, 9, buf, 9, D));
    F(H5Aget_info_by_idx(g, ".", H5_INDEX_NAME, H5_ITER_INC, 9, &ai, D));
    F(H5Adelete_by_idx(g, ".", H5_INDEX_NAME, H5_ITER_INC, 9, D));
    F(H5Aget_info_by_name(g, ".", "nobody", &ai, D));
    F(H5Aopen_name(g, "nobody"));
    F(H5Adelete(g, "nobody"));
    F(H5Arename(g, "nobody", "x"));
    F(H5Arename(g, "aa", "mm"));

    s = H5Screate_simple(1, &two, NULL);
    F(H5Acreate2(g, "aa", H5T_NATIVE_INT, s, D, D));
    OK(a = H5Acreate_by_name(f, "oa", "pair", H5T_STD_I16BE, s, D, D, D));
    OK(H5Awrite(a, H5T_NATIVE_INT, v));
    OK(H5Aread(a, H5T_NATIVE_DOUBLE, dv));
    printf("pair %g %g\n", dv[0], dv[1]);
    F(H5Aread(a, H5T_C_S1, dv));
    P(H5Aget_storage_size(a));
    OK(H5Aget_info(a, &ai));
    P(ai.data_size);
    OK(t = H5Aget_space(a));
    P(H5Sget_simple_extent_npoints(t));
    OK(H5Sclose(t));
    OK(t = H5Aget_type(a));
    P(H5Tequal(t, H5T_STD_I16BE));
    OK(H5Tclose(t));
#ifndef USE_HDF5                                /* an extension */
    OK(t = H5Tcopy(a));
    OK(H5Tequal(t, H5T_STD_I16BE) == 1 ? 0 : -1);
    OK(H5Tclose(t));
#endif
    OK(p = H5Aget_create_plist(a));
    P(H5Iget_type(p));
    OK(H5Pclose(p));
    show_name(a);
    OK(H5Aclose(a));
    OK(a = H5Acreate1(g, "text", H5T_C_S1, s, D));
    OK(H5Aclose(a));
    OK(H5Arename(g, "text", "renamed"));
    OK(H5Arename_by_name(f, "oa", "renamed", "twice", D));
    P(H5Aexists(g, "text"));
    P(H5Aexists_by_name(f, "oa", "twice", D));
    OK(H5Adelete_by_name(f, "oa", "twice", D));
    OK(H5Adelete_by_idx(f, "oa", H5_INDEX_CRT_ORDER, H5_ITER_INC, 0, D));
    OK(H5Aget_info_by_name(f, "oa", "pair", &ai, D));
    P(ai.corder);
    printf("left:");
    OK(H5Aiterate2(g, H5_INDEX_CRT_ORDER, H5_ITER_INC, NULL, on_attr, NULL));
    printf("\n");

    /* strings of any length, one of them null */
    t = H5Tcopy(H5T_C_S1);
    OK(H5Tset_size(t, H5T_VARIABLE));
    OK(a = H5Acreate2(g, "strings", t, s, D, D));
    OK(H5Awrite(a, t, strs));
    OK(H5Aread(a, t, sb));
    printf("strings '%s' %d\n", sb[0], sb[1] == NULL);
    OK(H5Dvlen_reclaim(t, s, D, sb));
    OK(H5Aclose(a));
    OK(H5Tclose(t));
    OK(H5Sclose(s));
    /* a type of its own, no elements and no space at all */
    OK(t = H5Topen1(f, "g/kind"));
    s = H5Screate_simple(1, &none, NULL);
    OK(a = H5Acreate2(g, "empty", t, s, D, D));
    OK(H5Aread(a, H5T_NATIVE_INT, back));
    OK(H5Aclose(a));
    OK(H5Sclose(s));
    OK(a = H5Aopen(g, "empty", D));
    OK(s = H5Aget_type(a));
    P(H5Tcommitted(s));
    OK(H5Tclose(s));
    OK(H5Aclose(a));
    s = H5Screate(H5S_NULL);
    OK(a = H5Acreate2(g, "null", t, s, D, D));
    OK(H5Aclose(a));
    OK(H5Sclose(s));
    OK(a = H5Aopen(g, "null", D));
    OK(s = H5Aget_space(a));
    P(H5Sget_simple_extent_type(s));
    OK(H5Sclose(s));
    OK(H5Aclose(a));
    OK(H5Tclose(t));
    OK(H5Gclose(g));
}

static void show_ints(const int* v, int n) {
    int i;
    for (i = 0; i < n; i++) {
        printf(" %d", v[i]);
    }
    printf("\n");
}

static void datasets(hid_t f) {
    hid_t s, m, d, p, q, t, lc, all;
    hsize_t dim[2] = {5, 6}, mx[2] = {H5S_UNLIMITED, 6}, ch[2] = {2, 4}, n, off[2] = {2, 4}, big[2] = {7, 6}, small[2] = {3, 6}, wrong[2] = {1, 0};
    hsize_t st[2] = {1, 1}, ct[2] = {3, 2}, pts[3][2] = {{4, 5}, {0, 0}, {2, 2}}, three = 3, four = 4;
    H5D_space_status_t ss;
    H5D_layout_t lay;
    int v[5][6], back[7][6], i, j, fill = -3, raw[8], got[8];
    unsigned mask;
    uint32_t filt;
    haddr_t addr;
    hssize_t move[2] = {1, 1};
    size_t cs;
    printf("---- datasets\n");
    for (i = 0; i < 5; i++)
        for (j = 0; j < 6; j++) {
            v[i][j] = 10 * i + j;
        }
    s = H5Screate_simple(2, dim, mx);
    p = H5Pcreate(H5P_DATASET_CREATE);
    F(H5Dcreate2(f, "extendible", H5T_NATIVE_INT, s, D, D, D));
    OK(H5Pset_layout(p, H5D_CHUNKED));
    F(H5Dcreate2(f, "no chunk size", H5T_NATIVE_INT, s, D, p, D));
    OK(H5Pset_chunk(p, 2, ch));
    OK(H5Pset_fill_value(p, H5T_NATIVE_INT, &fill));
    OK(H5Pset_attr_creation_order(p, H5P_CRT_ORDER_TRACKED));
    OK(d = H5Dcreate2(f, "chunks", H5T_NATIVE_INT, s, D, p, D));
    F(H5Dcreate2(f, "chunks", H5T_NATIVE_INT, s, D, p, D));
    F(H5Dcreate2(f, "no/parent", H5T_NATIVE_INT, s, D, p, D));
    OK(H5Dget_space_status(d, &ss));
    P(ss);
    OK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, back));
    P(back[4][5] + back[0][0]);
    /* part of it, moved by an offset */
    OK(H5Sselect_hyperslab(s, H5S_SELECT_SET, st, NULL, ct, NULL));
    OK(H5Soffset_simple(s, move));
    m = H5Screate_simple(2, ct, NULL);
    OK(H5Dwrite(d, H5T_NATIVE_INT, m, s, D, v));
    OK(H5Dget_space_status(d, &ss));
    P(ss);
    OK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, back));
    for (i = 0; i < 5; i++) {
        show_ints(back[i], 6);
    }
    OK(H5Dwrite(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, v));
    OK(H5Dflush(d));
    OK(H5Dget_space_status(d, &ss));
    P(ss != H5D_SPACE_STATUS_NOT_ALLOCATED);
    OK(H5Drefresh(d));
    OK(all = H5Dget_space(d));
    OK(H5Dget_num_chunks(d, all, &n));
    P(n);
    OK(H5Dget_chunk_info(d, all, 3, pts[1], &mask, &addr, &n));
    printf("chunk 3 at %d %d mask %u size %d known %d\n", (int)pts[1][0], (int)pts[1][1], mask, (int)n, addr != HADDR_UNDEF);
    pts[1][0] = pts[1][1] = 0;
    STRICT(H5Dget_chunk_info(d, all, 99, NULL, &mask, &addr, &n));
    OK(H5Dget_chunk_info_by_coord(d, off, &mask, &addr, &n));
    printf("chunk mask %u size %d\n", mask, (int)n);
    OK(H5Dget_chunk_storage_size(d, off, &n));
    P(n);
    filt = 7;
    OK(H5Dread_chunk(d, D, off, &filt, raw));
    P(filt);
    show_ints(raw, 8);
    for (i = 0; i < 8; i++) {
        raw[i] = 1000 + i;
    }
    OK(H5Dwrite_chunk(d, D, 0, off, sizeof(raw), raw));
    F(H5Dread_chunk(d, D, wrong, &filt, raw));
    F(H5Dwrite_chunk(d, D, 0, wrong, sizeof(raw), raw));
    OK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, back));
    show_ints(back[2 * 6 / 6], 6);
    /* other sizes */
    OK(H5Dset_extent(d, big));
    OK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, back));
    show_ints(back[6], 6);
    OK(H5Dset_extent(d, small));
    small[0] = 2;
    OK(H5Dextend(d, small));
    OK(q = H5Dget_space(d));
    OK(H5Sget_simple_extent_dims(q, pts[1], NULL));
    P(pts[1][0]);
    pts[1][0] = pts[1][1] = 0;
    OK(H5Sclose(q));
    big[1] = 7;
    F(H5Dset_extent(d, big));
    OK(q = H5Dget_create_plist(d));
    OK(H5Pget_attr_creation_order(q, &mask));
    P(mask);
    OK(H5Pclose(q));
    OK(q = H5Dget_access_plist(d));
    P(H5Iget_type(q));
    OK(H5Pclose(q));
    P(H5Dget_offset(d) == HADDR_UNDEF);
    OK(H5Sselect_elements(s, H5S_SELECT_SET, 3, &pts[0][0]));
    F(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, s, D, back));
    OK(H5Dclose(d));
    OK(H5Sclose(s));
    OK(H5Sclose(m));

    /* contiguous and compact, points, conversions */
    for (i = 0; i < 2; i++) {
        s = H5Screate_simple(2, dim, NULL);
        lay = i ? H5D_COMPACT : H5D_CONTIGUOUS;
        OK(H5Pset_layout(p, lay));
        OK(d = H5Dcreate1(f, i ? "compact" : "contiguous", H5T_STD_I16BE, s, p));
        OK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, back));
        P(back[2][2]);
        OK(H5Dwrite(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, v));
        OK(H5Dget_space_status(d, &ss));
        P(ss);
        P(H5Dget_storage_size(d));
        P(H5Dget_offset(d) != HADDR_UNDEF);
        F(H5Dget_num_chunks(d, all, &n));
        F(H5Dset_extent(d, big));
        m = H5Screate_simple(1, &three, NULL);
        pts[0][0] = 4, pts[0][1] = 5;
        OK(H5Sselect_elements(s, H5S_SELECT_SET, 3, &pts[0][0]));
        OK(H5Dread(d, H5T_NATIVE_INT, m, s, D, got));
        show_ints(got, 3);
        got[0] = 500;
        OK(H5Dwrite(d, H5T_NATIVE_INT, m, s, D, got));
        OK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, back));
        show_ints(back[4], 6);
        STRICT(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, m, D, got));
        F(H5Dread(d, H5T_C_S1, m, s, D, got));
        F(H5Dwrite(d, H5T_C_S1, m, s, D, got));
        OK(H5Sclose(m));
        m = H5Screate_simple(1, &four, NULL);
        F(H5Dread(d, H5T_NATIVE_INT, m, s, D, got));
        F(H5Dwrite(d, H5T_NATIVE_INT, m, s, D, got));
        OK(H5Sclose(m));
        OK(H5Dclose(d));
        OK(H5Sclose(s));
    }
    OK(H5Pclose(p));
    OK(H5Sclose(all));

    /* no name yet, and parents that do not exist yet */
    s = H5Screate(H5S_SCALAR);
    OK(d = H5Dcreate_anon(f, H5T_NATIVE_INT, s, D, D));
    OK(H5Dwrite(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, &fill));
    OK(H5Olink(d, f, "named later", D, D));
    OK(H5Dclose(d));
    lc = H5Pcreate(H5P_LINK_CREATE);
    OK(H5Pset_create_intermediate_group(lc, 1));
    OK(d = H5Dcreate2(f, "a/b/c", H5T_NATIVE_INT, s, lc, D, D));
    show_name(d);
    OK(H5Dclose(d));
    OK(H5Pclose(lc));
    OK(H5Sclose(s));
    s = H5Screate(H5S_NULL);
    OK(d = H5Dcreate2(f, "null", H5T_NATIVE_INT, s, D, D, D));
    OK(q = H5Dget_space(d));
    P(H5Sget_simple_extent_type(q));
    P(H5Dget_storage_size(d));
    OK(H5Sclose(q));
    OK(H5Dclose(d));
    OK(H5Sclose(s));

    /* unusual types in a file: padded and short numbers, a tag, lists in records in lists */
    t = H5Tcopy(H5T_STD_I32LE);
    OK(H5Tset_precision(t, 9));
    OK(H5Tset_offset(t, 5));
    OK(H5Tset_pad(t, H5T_PAD_ONE, H5T_PAD_ONE));
    s = H5Screate_simple(1, &four, NULL);
    OK(d = H5Dcreate2(f, "nine bits", t, s, D, D, D));
    got[0] = -1, got[1] = 100, got[2] = 9999, got[3] = -9999;
    OK(H5Dwrite(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, got));
    OK(H5Dread(d, t, H5S_ALL, H5S_ALL, D, raw));
    printf("stored %08x %08x %08x %08x\n", (unsigned)raw[0], (unsigned)raw[1], (unsigned)raw[2], (unsigned)raw[3]);
    OK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, got));
    show_ints(got, 4);
    OK(H5Dclose(d));
    OK(H5Tclose(t));
    t = H5Tcreate(H5T_OPAQUE, 4);
    OK(H5Tset_tag(t, "four bytes"));
    OK(d = H5Dcreate2(f, "opaque", t, s, D, D, D));
    OK(H5Dwrite(d, t, H5S_ALL, H5S_ALL, D, got));
    OK(H5Dclose(d));
    OK(H5Tclose(t));
    OK(d = H5Dopen2(f, "opaque", D));
    OK(t = H5Dget_type(d));
    {
        char* tag = H5Tget_tag(t);
        printf("tag %s\n", tag);
        H5free_memory(tag);
    }
    memset(raw, 0, sizeof(raw));
    OK(H5Dread(d, t, H5S_ALL, H5S_ALL, D, raw));
    show_ints(raw, 4);
    OK(H5Tclose(t));
    OK(t = H5Tcopy(d));
    P(H5Tget_class(t));
    OK(H5Tclose(t));
    OK(H5Dclose(d));
    OK(H5Sclose(s));
    {
        typedef struct {
            int id;
            hvl_t list;
            char* s;
            char fixed[5];
        } item_t;
        item_t in[2], out[2];
        int l1[3] = {7, 8, 9}, l2[1] = {4};
        hsize_t two = 2, size = 0;
        hid_t il = H5Tvlen_create(H5T_NATIVE_INT), vs = H5Tcopy(H5T_C_S1), f5 = H5Tcopy(H5T_C_S1), ar, one;
        memset(in, 0, sizeof(in));
        OK(H5Tset_size(vs, H5T_VARIABLE));
        OK(H5Tset_size(f5, 5));
        t = H5Tcreate(H5T_COMPOUND, sizeof(item_t));
        OK(H5Tinsert(t, "id", HOFFSET(item_t, id), H5T_NATIVE_INT));
        OK(H5Tinsert(t, "list", HOFFSET(item_t, list), il));
        OK(H5Tinsert(t, "s", HOFFSET(item_t, s), vs));
        OK(H5Tinsert(t, "fixed", HOFFSET(item_t, fixed), f5));
        in[0].id = 1, in[0].list.len = 3, in[0].list.p = l1, in[0].s = (char*)"text", strcpy(in[0].fixed, "abcd");
        in[1].id = 2, in[1].list.len = 1, in[1].list.p = l2, in[1].s = (char*)"", strcpy(in[1].fixed, "");
        s = H5Screate_simple(1, &two, NULL);
        OK(d = H5Dcreate2(f, "items", t, s, D, D, D));
        OK(H5Dwrite(d, t, H5S_ALL, H5S_ALL, D, in));
        OK(H5Dvlen_get_buf_size(d, t, s, &size));
        P(size);
        OK(H5Dread(d, t, H5S_ALL, H5S_ALL, D, out));
        for (i = 0; i < 2; i++) {
            printf("item %d '%s' '%s':", out[i].id, out[i].s, out[i].fixed);
            show_ints((int*)out[i].list.p, (int)out[i].list.len);
        }
        OK(H5Dvlen_reclaim(t, s, D, out));
        OK(H5Dclose(d));
        put_attr(f, "on the root", 3);
        OK(one = H5Acreate2(f, "items", t, s, D, D));
        OK(H5Awrite(one, t, in));
        OK(H5Aclose(one));
        /* arrays of variable-length strings */
        OK(ar = H5Tarray_create2(vs, 1, &two));
        {
            const char* as[2][2] = {{"p", "qq"}, {"rrr", ""}};
            char* ab[2][2];
            OK(d = H5Dcreate2(f, "array of strings", ar, s, D, D, D));
            OK(H5Dwrite(d, ar, H5S_ALL, H5S_ALL, D, as));
            OK(H5Dvlen_get_buf_size(d, ar, s, &size));
            P(size);
            OK(H5Dread(d, ar, H5S_ALL, H5S_ALL, D, ab));
            printf("strings %s %s %s '%s'\n", ab[0][0], ab[0][1], ab[1][0], ab[1][1]);
            OK(H5Dvlen_reclaim(ar, s, D, ab));
            OK(H5Dclose(d));
        }
        OK(H5Tclose(ar));
        OK(H5Tclose(t));
        OK(H5Tclose(il));
        OK(H5Tclose(vs));
        OK(H5Tclose(f5));
        OK(H5Sclose(s));
    }
    (void)cs;
}

static void types_in_files(hid_t f) {
    hid_t t, u, d, s, p;
    short ev[3] = {0, 1, 5}, lv;
    int iv, seen[3];
    hsize_t three = 3;
    printf("---- named types, enums\n");
    t = H5Tenum_create(H5T_NATIVE_SHORT);
    lv = 0;
    OK(H5Tenum_insert(t, "A", &lv));
    lv = 1;
    OK(H5Tenum_insert(t, "B", &lv));
    lv = 5;
    OK(H5Tenum_insert(t, "C", &lv));
    P(H5Tcommitted(t));
    OK(H5Tcommit_anon(f, t, D, D));
    P(H5Tcommitted(t));
    F(H5Tcommit2(f, "again", t, D, D, D));
    F(H5Tset_size(t, 4));
    OK(H5Olink(t, f, "letters", D, D));
    OK(p = H5Tget_create_plist(t));
    P(H5Iget_type(p));
    OK(H5Pclose(p));
    OK(H5Tflush(t));
    OK(H5Trefresh(t));
    s = H5Screate_simple(1, &three, NULL);
    OK(d = H5Dcreate2(f, "spelled", t, s, D, D, D));
    OK(H5Dwrite(d, t, H5S_ALL, H5S_ALL, D, ev));
    F(H5Tcommit2(f, "int", H5T_NATIVE_INT, D, D, D));
    /* members are matched by name, whatever their values */
    u = H5Tenum_create(H5T_NATIVE_INT);
    iv = 30;
    OK(H5Tenum_insert(u, "C", &iv));
    iv = 10;
    OK(H5Tenum_insert(u, "A", &iv));
    iv = 20;
    OK(H5Tenum_insert(u, "B", &iv));
    OK(H5Dread(d, u, H5S_ALL, H5S_ALL, D, seen));
    show_ints(seen, 3);
    OK(H5Tclose(u));
    OK(u = H5Dget_type(d));
    P(H5Tcommitted(u));
    P(H5Tequal(u, t));
    show_name(u);
    OK(H5Tclose(u));
    OK(H5Dclose(d));
    OK(H5Sclose(s));
    OK(H5Tclose(t));
}

static void objects(hid_t f) {
    hid_t o, p, g, e, d;
    H5O_info_t oi, oj;
    int i, v[3];
    char buf[64];
    printf("---- objects\n");
    OK(H5Oget_info_by_name(f, "letters", &oi, D));
    P(oi.rc);
    OK(H5Oget_info_by_name(f, "g/kind", &oi, D));
    P(oi.rc);
    OK(o = H5Oopen(f, "g/zebra", D));
    P(H5Iget_type(o));
    OK(H5Oget_info(o, &oi));
    P(oi.type);
    P(oi.rc);
    OK(H5Oget_info2(o, &oi, H5O_INFO_BASIC));
    OK(H5Oget_info_by_name2(f, "g/zebra", &oj, H5O_INFO_BASIC, D));
    P(oi.addr == oj.addr && oi.fileno == oj.fileno);
    OK(H5Oincr_refcount(o));
    OK(H5Oget_info(o, &oi));
    P(oi.rc);
    OK(H5Odecr_refcount(o));
    OK(H5Oflush(o));
    OK(H5Orefresh(o));
    OK(H5Oclose(o));
    OK(o = H5Oopen_by_addr(f, oi.addr));
    P(H5Iget_type(o));
    OK(H5Oclose(o));
    OK(o = H5Oopen_by_idx(f, "g", H5_INDEX_NAME, H5_ITER_INC, 5, D));
    show_name(o);
    OK(H5Oclose(o));
    F(H5Oopen(f, "nothing", D));
    P(H5Oexists_by_name(f, "g/ant", D));
    OK(H5Lcreate_soft("nowhere", f, "dangling", D, D));
    P(H5Oexists_by_name(f, "dangling", D));
    OK(H5Oset_comment_by_name(f, "g/zebra", "stripes", D));
    P(H5Oget_comment_by_name(f, "g/zebra", buf, sizeof(buf), D));
    printf("'%s'\n", buf);

    /* copies within the file and into another one */
    OK(e = H5Fcreate("copies.h5", H5F_ACC_TRUNC, D, D));
    p = H5Pcreate(H5P_OBJECT_COPY);
    for (i = 0; i < 3; i++) {
        const unsigned how[3] = {0, H5O_COPY_SHALLOW_HIERARCHY_FLAG, H5O_COPY_WITHOUT_ATTR_FLAG};
        char name[20];
        sprintf(name, "copy%d", i);
        OK(H5Pset_copy_object(p, how[i]));
        OK(H5Ocopy(f, "g", i == 1 ? f : e, name, p, D));
        printf("copy %u:", how[i]);
        OK(H5Ovisit_by_name(i == 1 ? f : e, name, H5_INDEX_NAME, H5_ITER_INC, on_object, NULL, D));
        printf("\n");
    }
    /* soft links replaced by what they lead to, if it exists */
    OK(g = H5Gcreate2(f, "softly", D, D, D));
    OK(H5Lcreate_soft("/contiguous", g, "to data", D, D));
    OK(H5Lcreate_soft("/g/middle", g, "to group", D, D));
    OK(H5Gclose(g));
    OK(H5Pset_copy_object(p, H5O_COPY_EXPAND_SOFT_LINK_FLAG));
    OK(H5Ocopy(f, "softly", e, "expanded", p, D));
    OK(H5Ovisit_by_name(e, "expanded", H5_INDEX_NAME, H5_ITER_INC, on_object, NULL, D));
    printf("\n");
    OK(H5Pclose(p));
    F(H5Ocopy(f, "nothing", e, "x", D, D));
    F(H5Ocopy(f, "g", e, "copy0", D, D));
    {
        const char* names[] = {"chunks", "contiguous", "compact", "items", "array of strings", "spelled", "letters", "oa", "ta", "null", "opaque", "nine bits"};
        for (i = 0; i < 12; i++) {
            OK(H5Ocopy(f, names[i], e, names[i], D, D));
            OK(H5Oget_info_by_name(e, names[i], &oi, D));
            printf("%s %d %d\n", names[i], (int)oi.type, (int)oi.num_attrs);
        }
        OK(H5Ocopy(f, "spelled", f, "spelled too", D, D));
        OK(H5Ocopy(f, "items", f, "items too", D, D));
    }
    OK(H5Fclose(e));
    OK(e = H5Fopen("copies.h5", H5F_ACC_RDONLY, D));
    STRICT(H5Ocopy(f, "g", e, "late", D, D));      /* libhdf5 1.10 cannot close the file afterwards */
    OK(d = H5Dopen2(e, "copy0/zebra", D));
    OK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, v));
    show_ints(v, 3);
    OK(H5Dclose(d));
    OK(H5Fclose(e));
    OK(g = H5Gopen2(f, "copy1", D));
    show_name(g);
    OK(H5Gclose(g));
}

static void references(hid_t f) {
    hobj_ref_t r[3];
    hdset_reg_ref_t rr[3], other;
    hid_t s, d, o, sp, v;
    hsize_t three = 3, st[2] = {1, 2}, ct[2] = {2, 3}, pts[2][2] = {{4, 4}, {0, 1}}, lo[2], hi[2];
    H5O_type_t ot;
    char name[40];
    int i;
    printf("---- references\n");
    (void)other;
    OK(H5Rcreate(&r[0], f, "g", H5R_OBJECT, -1));
    OK(H5Rcreate(&r[1], f, "contiguous", H5R_OBJECT, -1));
    OK(H5Rcreate(&r[2], f, "letters", H5R_OBJECT, -1));
    F(H5Rcreate(&r[2], f, "nothing", H5R_OBJECT, -1));
    OK(d = H5Dopen2(f, "contiguous", D));
    OK(sp = H5Dget_space(d));
    OK(H5Sselect_hyperslab(sp, H5S_SELECT_SET, st, NULL, ct, NULL));
    OK(H5Rcreate(&rr[0], f, "contiguous", H5R_DATASET_REGION, sp));
    OK(H5Sselect_elements(sp, H5S_SELECT_SET, 2, &pts[0][0]));
    OK(H5Rcreate(&rr[1], f, "contiguous", H5R_DATASET_REGION, sp));
    st[0] = 3, st[1] = 0;
    ct[0] = 1;
    {
        hsize_t a[2] = {1, 2}, b[2] = {2, 3};
        OK(H5Sselect_hyperslab(sp, H5S_SELECT_SET, a, NULL, b, NULL));
    }
    OK(H5Sselect_hyperslab(sp, H5S_SELECT_OR, st, NULL, ct, NULL));
    OK(H5Rcreate(&rr[2], f, "contiguous", H5R_DATASET_REGION, sp));
    STRICT(H5Rcreate(&other, f, "g", H5R_DATASET_REGION, sp));
    OK(H5Sclose(sp));
    OK(H5Dclose(d));
    s = H5Screate_simple(1, &three, NULL);
    OK(d = H5Dcreate2(f, "refs", H5T_STD_REF_OBJ, s, D, D, D));
    OK(H5Dwrite(d, H5T_STD_REF_OBJ, H5S_ALL, H5S_ALL, D, r));
    OK(H5Dclose(d));
    OK(d = H5Dcreate2(f, "regions", H5T_STD_REF_DSETREG, s, D, D, D));
    OK(H5Dwrite(d, H5T_STD_REF_DSETREG, H5S_ALL, H5S_ALL, D, rr));
    memset(rr, 0, sizeof(rr));
    OK(H5Dread(d, H5T_STD_REF_DSETREG, H5S_ALL, H5S_ALL, D, rr));
    for (i = 0; i < 3; i++) {
        OK(H5Rget_obj_type2(f, H5R_OBJECT, &r[i], &ot));
        printf("%d %d", (int)ot, (int)H5Rget_obj_type1(f, H5R_OBJECT, &r[i]));
        OK(H5Rget_name(f, H5R_OBJECT, &r[i], name, sizeof(name)));
        printf(" %s", name);
        OK(o = H5Rdereference1(f, H5R_OBJECT, &r[i]));
        printf(" %d\n", (int)H5Iget_type(o));
        OK(H5Oclose(o));
        OK(o = H5Rdereference2(d, D, H5R_DATASET_REGION, &rr[i]));
        show_name(o);
        OK(H5Oclose(o));
        OK(v = H5Rget_region(d, H5R_DATASET_REGION, &rr[i]));
        printf("region %d %d", (int)H5Sget_select_type(v), (int)H5Sget_select_npoints(v));
        OK(H5Sget_select_bounds(v, lo, hi));
        printf(" %d %d - %d %d\n", (int)lo[0], (int)lo[1], (int)hi[0], (int)hi[1]);
        OK(H5Sclose(v));
    }
    F(H5Rget_region(d, H5R_OBJECT, &r[0]));
    memset(r, 0, sizeof(r));
    F(H5Rdereference2(f, D, H5R_OBJECT, &r[0]));
    F(H5Rget_obj_type2(f, (H5R_type_t)7, &r[0], &ot));
    F(H5Rget_obj_type1(f, (H5R_type_t)7, &r[0]));
    F(H5Rcreate(&r[0], f, "g", (H5R_type_t)7, -1));
    OK(H5Dclose(d));
    OK(H5Sclose(s));
}

static herr_t on_scale(hid_t did, unsigned dim, hid_t scale, void* d) {
    char n[20] = "";
    (void)did;
    H5DSget_scale_name(scale, n, sizeof(n));
    printf(" %u:%s", dim, n);
    return d ? 8 : 0;
}

static void scales(hid_t f) {
    hid_t d, x, y;
    char b[30] = "?";
    int i;
    printf("---- dimension scales\n");
    OK(d = H5Dopen2(f, "contiguous", D));
    put_data(f, "xs", 6);
    put_data(f, "ys", 5);
    OK(x = H5Dopen2(f, "xs", D));
    OK(y = H5Dopen2(f, "ys", D));
    P(H5DSis_scale(x));
    OK(H5DSset_scale(x, "along x"));
    P(H5DSis_scale(x));
    OK(H5DSattach_scale(d, x, 1));
    OK(H5DSattach_scale(d, y, 0));
    OK(H5DSattach_scale(d, y, 1));
    P(H5DSis_scale(y));
    P(H5DSis_attached(d, x, 1));
    P(H5DSis_attached(d, x, 0));
    P(H5DSget_num_scales(d, 0));
    P(H5DSget_num_scales(d, 1));
    P(H5DSget_scale_name(x, b, sizeof(b)));
    printf("'%s'\n", b);
    OK(H5DSiterate_scales(d, 1, NULL, on_scale, NULL));
    i = 1;
    P(H5DSiterate_scales(d, 1, &i, on_scale, &i));
    OK(H5DSset_label(d, 0, "rows"));
    OK(H5DSset_label(d, 1, "columns"));
    OK(H5DSset_label(d, 0, "lines"));
    OK(H5DSget_label(d, 0, b, sizeof(b)));
    printf("label '%s'\n", b);
    OK(H5DSget_label(d, 1, b, sizeof(b)));
    printf("label '%s'\n", b);
    P(H5DSget_label(x, 0, NULL, 0));
    OK(H5DSdetach_scale(d, y, 1));
    P(H5DSget_num_scales(d, 1));
    P(H5DSis_attached(d, y, 1));
    F(H5DSattach_scale(d, x, 5));
    F(H5DSattach_scale(d, d, 0));
    F(H5DSdetach_scale(d, x, 5));
    F(H5DSget_num_scales(d, 5));
    F(H5DSis_attached(d, x, 5));
    F(H5DSset_label(d, 5, "x"));
    F(H5DSget_label(d, 5, b, sizeof(b)));
    F(H5DSiterate_scales(d, 5, NULL, on_scale, NULL));
    OK(H5DSdetach_scale(d, y, 0));
    OK(H5DSdetach_scale(d, x, 1));
    printf("attributes:");
    OK(H5Aiterate2(d, H5_INDEX_NAME, H5_ITER_INC, NULL, on_attr, NULL));
    printf("\n");
    OK(H5Dclose(x));
    OK(H5Dclose(y));
    OK(H5Dclose(d));
}

/* rarer calls and their errors; packed records; a virtual dataset read in an irregular way */
static void more(hid_t f) {
    typedef struct {
        int a;
        unsigned short b;
        double c;
    } packed;
    const hsize_t n = 12, c = 4, two = 2, three = 3, off = 4, far = 400, unl = H5S_UNLIMITED, pts[3] = {7, 0, 2}, zero = 0;
    packed in[12], out[12];
    hid_t s, t, d, e, p, a, g, ro, t9, ms, vs;
    int v[40], i;
    hsize_t size = 0;
    char buf[8];
    unsigned mask;

    printf("---- more\n");
    /* N-bit packing of a record */
    OK(t9 = H5Tcopy(H5T_STD_I32LE));
    OK(H5Tset_precision(t9, 17));
    OK(t = H5Tcreate(H5T_COMPOUND, 14));
    OK(H5Tinsert(t, "a", 0, t9));
    OK(H5Tinsert(t, "b", 4, H5T_STD_U16BE));
    OK(H5Tinsert(t, "c", 6, H5T_IEEE_F64LE));
    OK(e = H5Tcreate(H5T_COMPOUND, sizeof(packed)));
    OK(H5Tinsert(e, "a", HOFFSET(packed, a), H5T_NATIVE_INT));
    OK(H5Tinsert(e, "b", HOFFSET(packed, b), H5T_NATIVE_USHORT));
    OK(H5Tinsert(e, "c", HOFFSET(packed, c), H5T_NATIVE_DOUBLE));
    OK(p = H5Pcreate(H5P_DATASET_CREATE));
    OK(H5Pset_chunk(p, 1, &c));
    OK(H5Pset_nbit(p));
    OK(s = H5Screate_simple(1, &n, NULL));
    OK(d = H5Dcreate2(f, "packed", t, s, D, p, D));
    for (i = 0; i < 12; i++) {
        in[i].a = 1000 * i - 5000, in[i].b = (unsigned short)(i * 3), in[i].c = i / 8.;
    }
    OK(H5Dwrite(d, e, H5S_ALL, H5S_ALL, D, in));
    P(H5Dget_storage_size(d));
    memset(v, 0, sizeof(v));
    memset(out, 0, sizeof(out));
    OK(H5Dread(d, e, H5S_ALL, H5S_ALL, D, out));
    printf("%d %d %g\n", out[11].a, out[11].b, out[11].c);
    P(H5Dget_chunk_storage_size(d, &off, &size));
    F(H5Dget_chunk_storage_size(d, &far, &size));
    OK(H5Dclose(d));
    OK(H5Pclose(p));
    OK(H5Tclose(t));
    OK(H5Tclose(e));
    OK(H5Tclose(t9));

    /* a chunk that is not there */
    OK(p = H5Pcreate(H5P_DATASET_CREATE));
    OK(H5Pset_chunk(p, 1, &c));
    OK(d = H5Dcreate2(f, "sparse", H5T_NATIVE_INT, s, D, p, D));
    F(H5Dread_chunk(d, D, &off, &mask, v));
    OK(H5Dwrite_chunk(d, D, 0, &off, 16, v));
    OK(H5Dclose(d));
    OK(H5Pclose(p));

    /* a grown virtual dataset: blocks of 2 in every 3, and points of it */
    put_data(f, "source", 12);
    OK(p = H5Pcreate(H5P_DATASET_CREATE));
    OK(vs = H5Screate_simple(1, &n, &unl));
    OK(H5Sselect_hyperslab(vs, H5S_SELECT_SET, &zero, &three, &unl, &two));
    OK(ms = H5Screate_simple(1, &n, &unl));
    OK(H5Sselect_hyperslab(ms, H5S_SELECT_SET, &zero, &two, &unl, &two));
    i = -1;
    OK(H5Pset_fill_value(p, H5T_NATIVE_INT, &i));
    OK(H5Pset_virtual(p, vs, ".", "source", ms));
    OK(H5Sselect_all(vs));
    OK(d = H5Dcreate2(f, "shown", H5T_NATIVE_INT, vs, D, p, D));
    OK(t = H5Dget_space(d));
    P(H5Sget_simple_extent_npoints(t));
    OK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, v));
    show_ints(v, 18);
    OK(H5Sselect_hyperslab(t, H5S_SELECT_SET, pts, NULL, &two, NULL));
    OK(H5Sselect_hyperslab(t, H5S_SELECT_OR, pts + 2, NULL, &three, NULL));
    {
        const hsize_t five = 5;
        hid_t m5 = H5Screate_simple(1, &five, NULL);
        P(H5Sget_select_npoints(t));
        OK(H5Dread(d, H5T_NATIVE_INT, m5, t, D, v));
        show_ints(v, 5);
        OK(H5Sclose(m5));
    }
    OK(H5Sclose(t));
    OK(H5Dclose(d));
    OK(a = H5Pcreate(H5P_DATASET_ACCESS));
    OK(H5Pset_virtual_view(a, H5D_VDS_FIRST_MISSING));
    OK(d = H5Dopen2(f, "shown", a));
    OK(t = H5Dget_space(d));
    P(H5Sget_simple_extent_npoints(t));
    OK(H5Sclose(t));
    OK(H5Dclose(d));
    OK(H5Pclose(a));
    OK(H5Pclose(p));
    OK(H5Sclose(vs));
    OK(H5Sclose(ms));
    OK(H5Sclose(s));

    /* links through what is missing; short buffers; names; predefined types */
    OK(H5Lcreate_soft("/nowhere/at/all", f, "broken", D, D));
    F(H5Lexists(f, "broken/x", D));
    P(H5Lexists(f, "broken", D));
    F(H5Lexists(f, "no/such/thing", D));
    memset(buf, 'z', sizeof(buf));
    OK(H5Lget_val(f, "broken", buf, 5, D));
    printf("%.5s\n", buf);
    show_name(f);
    P(H5Iis_valid(H5T_NATIVE_INT));
    P(H5Iis_valid(H5P_DATASET_CREATE));
    F(H5Ldelete(f, "/", D));
    F(H5Gcreate2(f, "/", D, D, D));
    F(H5Lcreate_hard(f, "source", f, "a/b/c/d", D, D));
    {
        H5O_info_t oi;
        OK(t = H5Tcopy(H5T_NATIVE_INT));
        F(H5Oget_info(t, &oi));
        OK(H5Tclose(t));
    }

    /* text that other programs wrote in attributes of dimension scales */
    put_data(f, "axis", 2);
    put_data(f, "table", 2);
    OK(d = H5Dopen2(f, "axis", D));
    OK(e = H5Dopen2(f, "table", D));
    OK(H5DSset_scale(d, "first"));
    OK(H5DSattach_scale(e, d, 0));
    P(H5DSis_scale(d));
    OK(s = H5Screate(H5S_SCALAR));
    OK(t = H5Tcopy(H5T_C_S1));
    OK(H5Tset_size(t, H5T_VARIABLE));
    OK(H5Adelete(d, "NAME"));
    OK(a = H5Acreate2(d, "NAME", t, s, D, D));
    {
        const char* q = "other";
        OK(H5Awrite(a, t, &q));
    }
    OK(H5Aclose(a));
    STRICT(H5DSget_scale_name(d, buf, 0) == 5 ? -1 : 0);
    OK(H5Tclose(t));
    OK(H5Sclose(s));
    OK(H5Dclose(d));
    OK(H5Dclose(e));

    /* the same file cannot be changed through a read-only one */
    OK(H5Fclose(H5Fcreate("empty.h5", H5F_ACC_TRUNC, D, D)));
    OK(ro = H5Fopen("files.h5", H5F_ACC_RDONLY, D));
    F(H5Lcreate_hard(f, "source", ro, "x", D, D));
    F(H5Lcreate_soft("a", ro, "x", D, D));
    F(H5Gcreate2(ro, "x", D, D, D));
    F(H5Adelete(ro, "x"));
    OK(g = H5Gopen2(ro, "/", D));
    F(H5Oset_comment(g, "x"));
    F(H5Ldelete_by_idx(ro, "/", H5_INDEX_NAME, H5_ITER_INC, 0, D));
    F(H5Lmove(ro, "a", ro, "b", D, D));
    OK(H5Gclose(g));
    OK(H5Fclose(ro));
    remove("empty.h5");
}

/* the extent of a virtual dataset that grows with its source, or with the number of sources */
static void growth(void) {
    const hsize_t unl = H5S_UNLIMITED, one = 1, two = 2, zero = 0, big = 20;
    printf("---- growth\n");
    for (int numbers = 0; numbers < 2; numbers++) {
        for (hsize_t start = 0; start < 2; start++) {
            for (hsize_t n = 0; n < 6; n++) {
                const hsize_t stride = 3, size = numbers ? 2 : n;
                hid_t f = H5Fcreate("growth.h5", H5F_ACC_TRUNC, D, D), s = H5Screate_simple(1, &size, NULL), p = H5Pcreate(H5P_DATASET_CREATE);
                hid_t d, ms, vs = H5Screate_simple(1, &big, &unl);
                for (int i = 0; i < (numbers ? (int)n / 2 : 1); i++) {
                    char name[8] = {'s', (char)('0' + i), 0};
                    OK(H5Dclose(H5Dcreate2(f, name, H5T_NATIVE_INT, s, D, D, D)));
                }
                OK(H5Sselect_hyperslab(vs, H5S_SELECT_SET, &start, &stride, &unl, &two));
                ms = H5Screate_simple(1, numbers ? &two : &big, numbers ? NULL : &unl);
                if (!numbers) {
                    OK(H5Sselect_hyperslab(ms, H5S_SELECT_SET, &zero, &one, &unl, &one));
                }
                OK(H5Pset_virtual(p, vs, ".", numbers ? "s%b" : "s0", ms));
                OK(H5Sselect_all(vs));
                OK(H5Dclose(H5Dcreate2(f, "v", H5T_NATIVE_INT, vs, D, p, D)));
                OK(H5Sclose(s));
                for (int last = 0; last < 2; last++) {
                    hid_t a = H5Pcreate(H5P_DATASET_ACCESS);
                    OK(H5Pset_virtual_view(a, last ? H5D_VDS_LAST_AVAILABLE : H5D_VDS_FIRST_MISSING));
                    OK(d = H5Dopen2(f, "v", a));
                    OK(s = H5Dget_space(d));
                    printf("%s from %d, %d, view %d: %d\n", numbers ? "numbers" : "one", (int)start, (int)n, last, (int)H5Sget_simple_extent_npoints(s));
                    OK(H5Sclose(s));
                    OK(H5Dclose(d));
                    OK(H5Pclose(a));
                }
                OK(H5Sclose(ms));
                OK(H5Sclose(vs));
                OK(H5Pclose(p));
                OK(H5Fclose(f));
            }
        }
    }
    remove("growth.h5");
}

/* what the two libraries wrote, read by either of them */
static void survey(const char* name) {
    hid_t f, d, t, n;
    int v[64];
    H5G_info_t gi;
    printf("---- survey\n");
    OK(f = H5Fopen(name, H5F_ACC_RDWR, D));
    if (f < 0) {
        return;
    }
    OK(H5Ovisit(f, H5_INDEX_NAME, H5_ITER_INC, on_object, NULL));
    printf("\n");
    OK(d = H5Gopen2(f, "g", D));
    OK(H5Literate(d, H5_INDEX_CRT_ORDER, H5_ITER_INC, NULL, on_link, NULL));
    OK(n = H5Gcreate2(d, "added later", D, D, D));
    OK(H5Gclose(n));
    printf("\n");
    OK(H5Literate(d, H5_INDEX_CRT_ORDER, H5_ITER_DEC, NULL, on_link, NULL));
    printf("\n");
    OK(H5Gget_info(d, &gi));
    P(gi.max_corder);
    OK(H5Gclose(d));
    OK(d = H5Gopen2(f, "ta", D));
    OK(H5Aiterate2(d, H5_INDEX_CRT_ORDER, H5_ITER_INC, NULL, on_attr, NULL));
    put_attr(d, "added later", 9);
    printf("\n");
    OK(H5Aiterate2(d, H5_INDEX_CRT_ORDER, H5_ITER_INC, NULL, on_attr, NULL));
    printf("\n");
    OK(H5Gclose(d));
    OK(d = H5Dopen2(f, "nine bits", D));
    OK(t = H5Dget_type(d));
    P(H5Tget_precision(t));
    P(H5Tget_offset(t));
    OK(H5Tclose(t));
    OK(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, v));
    show_ints(v, 4);
    OK(H5Dclose(d));
    OK(H5Fclose(f));
}

int main(int argc, char** argv) {
    hid_t f;
    quiet();
    if (argc > 1) {
        survey(argv[1]);
        return 0;
    }
    files();
    OK(f = H5Fcreate("objects.h5", H5F_ACC_TRUNC, D, D));
    links(f);
    attributes(f);
    datasets(f);
    types_in_files(f);
    objects(f);
    references(f);
    scales(f);
    more(f);
    growth();
    P(H5Fget_obj_count(f, H5F_OBJ_ALL));
    OK(H5Fclose(f));
    printf("---- end\n");
    return 0;
}
