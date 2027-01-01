/*
 * Files that h5py cannot be asked for, made once with libhdf5 and kept in tests/reference:
 *   gcc -I/usr/include/hdf5/serial gen_fixtures.c -L/usr/lib/x86_64-linux-gnu/hdf5/serial -lhdf5
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include <hdf5.h>
#include <string.h>

/* chunked data in a file with other B-tree sizes than usual; old and new format */
static void sizes(const char* name, int latest) {
    const hsize_t n = 30, c = 4;
    int v[30];
    hid_t fc = H5Pcreate(H5P_FILE_CREATE), fa = H5Pcreate(H5P_FILE_ACCESS), p = H5Pcreate(H5P_DATASET_CREATE), f, s, d;
    H5Pset_istore_k(fc, 2);
    H5Pset_sym_k(fc, 2, 2);
    if (latest) {
        H5Pset_libver_bounds(fa, H5F_LIBVER_LATEST, H5F_LIBVER_LATEST);
    }
    f = H5Fcreate(name, H5F_ACC_TRUNC, fc, fa);
    s = H5Screate_simple(1, &n, NULL);
    H5Pset_chunk(p, 1, &c);
    for (int i = 0; i < 30; i++) {
        v[i] = i * i;
    }
    for (int i = 0; i < 12; i++) {
        char k[8] = {'d', (char)('a' + i), 0};
        d = H5Dcreate2(f, k, H5T_STD_I32LE, s, H5P_DEFAULT, p, H5P_DEFAULT);
        H5Dwrite(d, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, H5P_DEFAULT, v);
        H5Dclose(d);
    }
    H5Fclose(f);
}

/* compressed chunks, except the ones cut by the edge of the dataset */
static void edges(const char* name) {
    const hsize_t n[2] = {10, 11}, most[2] = {H5S_UNLIMITED, 11}, c[2] = {4, 4};
    short v[110];
    hid_t fa = H5Pcreate(H5P_FILE_ACCESS), p = H5Pcreate(H5P_DATASET_CREATE), f, s, d;
    H5Pset_libver_bounds(fa, H5F_LIBVER_LATEST, H5F_LIBVER_LATEST);
    f = H5Fcreate(name, H5F_ACC_TRUNC, H5P_DEFAULT, fa);
    H5Pset_chunk(p, 2, c);
    H5Pset_shuffle(p);
    H5Pset_deflate(p, 6);
    H5Pset_chunk_opts(p, H5D_CHUNK_DONT_FILTER_PARTIAL_CHUNKS);
    for (int i = 0; i < 110; i++) {
        v[i] = (short)(3 * i);
    }
    for (int k = 0; k < 2; k++) {
        s = H5Screate_simple(2, n, k ? most : NULL);
        d = H5Dcreate2(f, k ? "grows" : "fixed", H5T_STD_I16LE, s, H5P_DEFAULT, p, H5P_DEFAULT);
        H5Dwrite(d, H5T_NATIVE_SHORT, H5S_ALL, H5S_ALL, H5P_DEFAULT, v);
        H5Dclose(d);
    }
    H5Fclose(f);
}

int main(void) {
    sizes("sizes_old.h5", 0);
    sizes("sizes_new.h5", 1);
    edges("edges.h5");
    return 0;
}
