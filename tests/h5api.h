/*
 * Shared by the h5api_*.c tests: plain HDF5 C programs that are built against libhdf5
 * (-DUSE_HDF5) and against NeoH5. They print what each call returns; the two builds must
 * print the same.
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#ifndef H5API_H
#define H5API_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef USE_HDF5
    #include <hdf5.h>
    #include <hdf5_hl.h>
    #if !H5_VERSION_GE(1,12,0)      /* newer than this libhdf5 */
        #define H5Fis_accessible(name, fapl) H5Fis_hdf5(name)
static herr_t H5Fget_fileno(hid_t f, unsigned long* no) {
    H5O_info_t i;
    const herr_t r = H5Oget_info(f, &i);
    *no = i.fileno;
    return r;
}
    #endif
#else
    #include "neoh5_hdf5.h"
#endif

/* the value of a call, whether a call fails, and a call that must work */
#define P(x) printf("%s: %lld\n", #x, (long long)(x))
#define F(x) printf("%s: %s\n", #x, (long long)(x) < 0 ? "refused" : "accepted")
#define OK(x) do { if ((long long)(x) < 0) { printf("FAILED: %s (line %d)\n", #x, __LINE__); } } while (0)

/* the same for a call that returns a new identifier, which is closed again */
#define FH(x) do { hid_t h_ = (x); printf("%s: %s\n", #x, h_ < 0 ? "refused" : "accepted"); if (h_ >= 0) { H5Idec_ref(h_); } } while (0)

/* a call that NeoH5 refuses although libhdf5 lets it pass */
#ifdef USE_HDF5
    #define STRICT(x) do { } while (0)
#else
    #define STRICT(x) do { if ((long long)(x) >= 0) { printf("FAILED to refuse: %s (line %d)\n", #x, __LINE__); } } while (0)
#endif

static void quiet(void) {
    OK(H5Eset_auto2(H5E_DEFAULT, NULL, NULL));
    setvbuf(stdout, NULL, _IOLBF, 1 << 14);
}
#endif
