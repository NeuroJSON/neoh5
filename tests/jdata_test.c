/*
 * A plain HDF5 program reading a JData file (api.pmat of test_jdata.py), copying it into an
 * HDF5 file, and writing and changing one. usage: jdata_test in.pmat out.h5 new.pmat back.h5
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "h5api.h"

static int bad = 0;
#define IS(x) do { if (!(x)) { printf("WRONG: %s (line %d)\n", #x, __LINE__); bad++; } } while (0)

/* a new document, chunk by chunk, with objects copied from an HDF5 file, then back into one */
static void writing(const char* from, const char* name, const char* back) {
    hsize_t dims[2] = {5, 6}, most[2] = {H5S_UNLIMITED, 6}, ck[2] = {2, 4}, off[2] = {4, 4}, size = 0, at[2], more[2] = {6, 6};
    int v[6][6], c[8], i, fill = -3;
    unsigned mask = 9;
    uint32_t filt = 9;
    haddr_t addr;
    double x[70];
    hid_t h, f = H5Fcreate(name, H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT), s = H5Screate_simple(2, dims, most);
    hid_t p = H5Pcreate(H5P_DATASET_CREATE), d, t;
    for (i = 0; i < 36; i++) {
        v[i / 6][i % 6] = i;
    }
    IS(f >= 0);
    H5Pset_chunk(p, 2, ck);
    H5Pset_fill_value(p, H5T_NATIVE_INT, &fill);
    d = H5Dcreate2(f, "plain", H5T_NATIVE_INT, s, H5P_DEFAULT, p, H5P_DEFAULT);
    IS(H5Dwrite(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, H5P_DEFAULT, v) == 0);
    for (i = 0; i < 2; i++) {       /* before and after it is in the file */
        IS(H5Dget_chunk_info(d, H5S_ALL, 5, at, &mask, &addr, &size) == 0 && at[0] == 4 && at[1] == 4 && mask == 0 && size == 32);
        IS(H5Dread_chunk(d, H5P_DEFAULT, off, &filt, c) == 0 && filt == 0);
        IS(c[0] == 28 && c[1] == 29 && c[2] == -3 && c[4] == -3 && c[7] == -3);
        IS(H5Fflush(f, H5F_SCOPE_GLOBAL) == 0);
    }
    for (i = 0; i < 8; i++) {
        c[i] = 100 + i;
    }
    off[0] = 2, off[1] = 0;
    IS(H5Dwrite_chunk(d, H5P_DEFAULT, 0, off, sizeof(c), c) == 0);
    IS(H5Dwrite_chunk(d, H5P_DEFAULT, 0, off, 16, c) < 0);
    IS(H5Dset_extent(d, more) == 0);
    IS(H5Dread(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, H5P_DEFAULT, v) == 0);
    IS(v[2][0] == 100 && v[3][3] == 107 && v[2][4] == 16 && v[4][5] == 29 && v[5][0] == -3);
    H5Dclose(d);

    H5Pset_deflate(p, 4);
    d = H5Dcreate2(f, "packed", H5T_NATIVE_INT, s, H5P_DEFAULT, p, H5P_DEFAULT);
    IS(H5Dwrite(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, H5P_DEFAULT, v) == 0);
    IS(H5Dread_chunk(d, H5P_DEFAULT, off, &filt, c) < 0);
    IS(H5Dwrite_chunk(d, H5P_DEFAULT, 0, off, sizeof(c), c) < 0);
    H5Dclose(d);
    t = H5Tcopy(H5T_NATIVE_INT);
    IS(H5Tcommit2(f, "type", t, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) < 0);
    H5Tclose(t);
    H5Pclose(p);
    H5Sclose(s);

    h = H5Fopen(from, H5F_ACC_RDONLY, H5P_DEFAULT);
    IS(H5Ocopy(h, "c", f, "c", H5P_DEFAULT, H5P_DEFAULT) == 0);
    H5Fclose(h);
    IS(H5Fclose(f) == 0);

    f = H5Fopen(name, H5F_ACC_RDWR, H5P_DEFAULT);
    IS(f >= 0);
    IS(H5Ldelete(f, "c/holes", H5P_DEFAULT) == 0);
    IS(H5Ocopy(f, "c/tiles", f, "tiles2", H5P_DEFAULT, H5P_DEFAULT) == 0);
    d = H5Dopen2(f, "tiles2", H5P_DEFAULT);
    IS(H5Dread(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, x) == 0 && x[69] == 69 && x[8] == 8);
    H5Dclose(d);
    IS(H5Fclose(f) == 0);

    f = H5Fopen(name, H5F_ACC_RDONLY, H5P_DEFAULT);
    h = H5Fcreate(back, H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    IS(H5Ocopy(f, "/", h, "c", H5P_DEFAULT, H5P_DEFAULT) == 0);
    H5Fclose(h);
    H5Fclose(f);
}

int main(int argc, char** argv) {
    hid_t f, d, p, s, g, t;
    double x[70];
    hsize_t n = 0, off[2] = {4, 3}, size = 0, dims[2];
    haddr_t addr = 0;
    unsigned mask = 1, flags;
    size_t nv = 8;
    unsigned v[8], cfg;
    char name[32];
    H5G_info_t gi;
    H5O_info_t oi;
    H5L_info_t li;
    H5D_space_status_t st;
    uint32_t filt;
    if (argc < 5) {
        return 2;
    }
    H5Eset_auto2(H5E_DEFAULT, NULL, NULL);
    IS(H5Fis_hdf5(argv[1]) == 0);
    f = H5Fopen(argv[1], H5F_ACC_RDONLY, H5P_DEFAULT);
    IS(f >= 0);
    IS(H5Gget_info(f, &gi) == 0 && gi.nlinks == 10);
    IS(H5Gcreate2(f, "new", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) < 0);

    d = H5Dopen2(f, "tiles", H5P_DEFAULT);
    IS(H5Dread(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, x) == 0 && x[69] == 69 && x[8] == 8);
    IS(H5Dget_num_chunks(d, H5S_ALL, &n) == 0 && n == 9);
    IS(H5Dget_chunk_info_by_coord(d, off, &mask, &addr, &size) == 0 && mask == 0 && size > 10 && addr > 0);
    IS(H5Dread_chunk(d, H5P_DEFAULT, off, &filt, x) < 0);
    IS(H5Dget_space_status(d, &st) == 0 && st == H5D_SPACE_STATUS_ALLOCATED);
    IS(H5Dget_storage_size(d) > 0);
    IS(H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, x) < 0);
    p = H5Dget_create_plist(d);
    IS(H5Pget_layout(p) == H5D_CHUNKED && H5Pget_chunk(p, 2, dims) == 2 && dims[0] == 4 && dims[1] == 3);
    IS(H5Pget_nfilters(p) == 2 && H5Pget_filter2(p, 1, &flags, &nv, v, sizeof(name), name, &cfg) == H5Z_FILTER_DEFLATE);
    H5Pclose(p);
    H5Dclose(d);

    d = H5Dopen2(f, "holes", H5P_DEFAULT);
    IS(H5Dget_space_status(d, &st) == 0 && st == H5D_SPACE_STATUS_PART_ALLOCATED);
    IS(H5Dread(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, x) == 0 && x[34] == 0 && x[35] == 35);
    H5Dclose(d);

    d = H5Dopen2(f, "cols", H5P_DEFAULT);
    p = H5Dget_create_plist(d);
    IS(H5Pget_layout(p) == H5D_CONTIGUOUS && H5Dget_num_chunks(d, H5S_ALL, &n) < 0);
    s = H5Dget_space(d);
    off[0] = 2, off[1] = 5, dims[0] = 3, dims[1] = 2;
    H5Sselect_hyperslab(s, H5S_SELECT_SET, off, NULL, dims, NULL);
    t = H5Screate_simple(2, dims, NULL);
    IS(H5Dread(d, H5T_NATIVE_DOUBLE, t, s, H5P_DEFAULT, x) == 0 && x[0] == 19 && x[5] == 34);
    H5Sclose(t);
    H5Sclose(s);
    H5Pclose(p);
    H5Dclose(d);

    d = H5Dopen2(f, "rows", H5P_DEFAULT);
    IS(H5Dget_offset(d) != HADDR_UNDEF && H5Aexists(d, "unit") == 1);
    IS(H5Oget_info(d, &oi) == 0 && oi.type == H5O_TYPE_DATASET && oi.num_attrs == 1);
    H5Dclose(d);
    d = H5Oopen_by_addr(f, oi.addr);
    IS(d >= 0);
    H5Oclose(d);
    IS(H5Oopen_by_addr(f, 3) < 0);
    IS(H5Lget_info(f, "link", &li, H5P_DEFAULT) == 0 && li.type == H5L_TYPE_SOFT);

    g = H5Fcreate(argv[2], H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    IS(H5Ocopy(f, "/", g, "c", H5P_DEFAULT, H5P_DEFAULT) == 0);
    H5Fclose(g);
    H5Fclose(f);
    writing(argv[2], argv[3], argv[4]);
    printf("%d wrong\n", bad);
    return bad ? 1 : 0;
}
