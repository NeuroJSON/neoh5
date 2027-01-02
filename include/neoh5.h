/*
 * NeoH5 - an independent, compact implementation of the HDF5 file format
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 *
 * neoh5.h - the native C API.
 *
 * Everything is a handle (nh5_t, a 64-bit integer; negative means failure).
 * A file holds a tree of nodes: groups hold named links to other nodes,
 * datasets hold n-d arrays of a type, and any node can carry attributes.
 * The same handles are accepted by the HDF5-compatible API in neoh5_hdf5.h.
 *
 * The ABI is plain C (no structs passed by value, no callbacks required) so
 * it can be bound from C, C++, Fortran (ISO_C_BINDING), Python (ctypes),
 * Rust (extern "C"), MATLAB/Octave (MEX) and WebAssembly (Emscripten).
 */
#ifndef NEOH5_H
#define NEOH5_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) && defined(NEOH5_SHARED)
#ifdef NEOH5_BUILD
#define NH5API __declspec(dllexport)
#else
#define NH5API __declspec(dllimport)
#endif
#elif defined(__GNUC__)
#define NH5API __attribute__((visibility("default")))
#else
#define NH5API
#endif

#define NEOH5_VERSION_MAJOR 0
#define NEOH5_VERSION_MINOR 2
#define NEOH5_VERSION_PATCH 0

typedef int64_t nh5_t;

/* handle kinds (equal to the HDF5 H5I_type_t codes) */
enum { NH5_BAD = -1, NH5_FILE = 1, NH5_GROUP = 2, NH5_TYPE = 3, NH5_SHAPE = 4,
       NH5_DATASET = 5, NH5_ATTR = 6, NH5_PROPS = 10
     };

/* type classes (equal to HDF5 H5T_class_t) */
enum { NH5_INT = 0, NH5_FLOAT = 1, NH5_TIME = 2, NH5_STRING = 3, NH5_BITS = 4,
       NH5_OPAQUE = 5, NH5_RECORD = 6, NH5_REF = 7, NH5_ENUM = 8, NH5_LIST = 9,
       NH5_ARRAY = 10, NH5_COMPLEX = 11
     };

/* predefined (native, little-endian on LE hosts) types; never closed */
#define NH5_I8   ((nh5_t)0x30000000001LL)
#define NH5_U8   ((nh5_t)0x30000000002LL)
#define NH5_I16  ((nh5_t)0x30000000003LL)
#define NH5_U16  ((nh5_t)0x30000000004LL)
#define NH5_I32  ((nh5_t)0x30000000005LL)
#define NH5_U32  ((nh5_t)0x30000000006LL)
#define NH5_I64  ((nh5_t)0x30000000007LL)
#define NH5_U64  ((nh5_t)0x30000000008LL)
#define NH5_F32  ((nh5_t)0x30000000009LL)
#define NH5_F64  ((nh5_t)0x3000000000ALL)
#define NH5_STR  ((nh5_t)0x3000000000BLL)   /* variable-length UTF-8 string (char*) */
#define NH5_LDBL ((nh5_t)0x3000000000CLL)   /* the platform's long double */

typedef struct {
    int cls;            /* NH5_INT ... NH5_COMPLEX */
    size_t size;        /* bytes per element in memory */
    int is_signed;      /* integers */
    int big_endian;
    int is_vlen_str;    /* variable-length string (element is char*) */
    int utf8;
    int nfields;        /* records / enum members */
    int rank;           /* arrays */
    uint64_t dims[32];
    int strpad;         /* fixed strings: 0 nullterm, 1 nullpad, 2 spacepad */
} nh5_typeinfo;

typedef struct {
    int layout;                 /* -1 auto, 0 compact, 1 contiguous, 2 chunked */
    const uint64_t* chunk;      /* chunk dims (rank entries) or NULL */
    int deflate;                /* 0-9, -1 none */
    int shuffle;                /* byte shuffle before deflate */
    int fletcher32;             /* checksum chunks */
    const void* fill;           /* one element of the dataset's memory type, or NULL */
    int lzf;                    /* LZF compression, faster than deflate */
    int nbit;                   /* store only the significant bits of each number */
    int scaleoffset;            /* store differences from each chunk's minimum in few bits: 1 on */
    int scale;                  /* its decimal digits kept (floats) or bits, 0 as needed (integers) */
} nh5_create_opts;

/* a part of a virtual dataset and the elements of another dataset that it shows. A null start is
 * all zeros, a null count goes to the end, a null stride is all ones. A count of UINT64_MAX is
 * unlimited: the virtual dataset grows with the source, or with the number of sources if a name
 * contains %b (0, 1, 2, ...) and the source's selection is limited */
typedef struct {
    const char* file;           /* relative to the virtual dataset's file; "." or NULL: the same file */
    const char* dataset;
    const uint64_t* start, * count, * stride;                       /* in the virtual dataset */
    int src_rank;
    const uint64_t* src_dims;   /* the source's extent */
    const uint64_t* src_start, * src_count, * src_stride;           /* in the source */
} nh5_vsource;

typedef size_t (*nh5_filter_fn)(unsigned flags, size_t ncd, const unsigned* cd,
                                size_t nbytes, size_t* bufsize, void** buf);

/* ---- errors: every call returns <0 on failure, details here (thread-local) */
NH5API const char* nh5_errmsg(void);
NH5API const char* nh5_version(void);

/* ---- files; mode: "r" read, "r+" read/write, "w" create/truncate, "x" create exclusive */
NH5API nh5_t nh5_open(const char* path, const char* mode);
NH5API int nh5_flush(nh5_t file);
NH5API int nh5_close(nh5_t h);                        /* any handle */
NH5API int nh5_is_hdf5(const char* path);
NH5API int nh5_is_jdata(const char* path);            /* a JData document in BJData (.pmat), which nh5_open reads too */
NH5API int nh5_kind(nh5_t h);

/* ---- tree */
NH5API nh5_t nh5_get(nh5_t loc, const char* path);    /* open group/dataset/named type */
NH5API int nh5_exists(nh5_t loc, const char* path);
NH5API nh5_t nh5_mkgroup(nh5_t loc, const char* path); /* creates missing parents */
NH5API int64_t nh5_nchildren(nh5_t group);
/* i-th child in name order; *kind gets the target node kind (NH5_GROUP/NH5_DATASET/NH5_TYPE)
 * or -2 for a soft link, -3 for an external link. Returns the name length. */
NH5API int nh5_child(nh5_t group, int64_t i, char* name, size_t cap, int* kind);
NH5API int nh5_unlink(nh5_t loc, const char* path);
NH5API int nh5_softlink(nh5_t loc, const char* path, const char* target);
NH5API int nh5_extlink(nh5_t loc, const char* path, const char* file, const char* target);
NH5API int nh5_hardlink(nh5_t loc, const char* path, nh5_t node);

/* ---- types */
NH5API nh5_t nh5_type_int(int bytes, int is_signed);
NH5API nh5_t nh5_type_float(int bytes);
NH5API nh5_t nh5_type_string(size_t len, int utf8);   /* len 0 = variable length */
NH5API nh5_t nh5_type_record(size_t size);
NH5API int nh5_type_add_field(nh5_t rec, const char* name, size_t offset, nh5_t ftype);
NH5API nh5_t nh5_type_array(nh5_t base, int rank, const uint64_t* dims);
NH5API nh5_t nh5_type_complex(nh5_t part);                          /* two floats; HDF5 2.0 and later read it */
NH5API nh5_t nh5_type_list(nh5_t base);               /* variable-length sequence */
NH5API nh5_t nh5_type_enum(nh5_t base);
NH5API int nh5_type_add_enum(nh5_t en, const char* name, const void* value);
NH5API nh5_t nh5_type_of(nh5_t dset_or_attr);         /* memory layout of the stored type */
NH5API nh5_t nh5_type_native(nh5_t type);
NH5API int nh5_type_info(nh5_t type, nh5_typeinfo* info);
NH5API int nh5_type_field(nh5_t type, int i, char* name, size_t cap, size_t* offset, nh5_t* ftype);
NH5API nh5_t nh5_type_base(nh5_t type);
NH5API int nh5_type_equal(nh5_t a, nh5_t b);

/* ---- shapes: rank and dims (max 32) of a dataset/attribute; maxdims may be NULL,
 *      unlimited dims are UINT64_MAX. Returns rank (0 scalar, -2 null). */
NH5API int nh5_shape(nh5_t dset_or_attr, uint64_t* dims, uint64_t* maxdims);

/* ---- datasets */
NH5API nh5_t nh5_create(nh5_t loc, const char* path, nh5_t type, int rank, const uint64_t* dims,
                        const uint64_t* maxdims, const nh5_create_opts* opts);
/* read/write a box (start/count NULL = everything) or a strided box (stride may be NULL) */
NH5API int nh5_read(nh5_t dset_or_attr, nh5_t memtype, const uint64_t* start, const uint64_t* count,
                    const uint64_t* stride, void* buf);
NH5API int nh5_write(nh5_t dset, nh5_t memtype, const uint64_t* start, const uint64_t* count,
                     const uint64_t* stride, const void* buf);
NH5API int nh5_resize(nh5_t dset, const uint64_t* dims);
NH5API nh5_t nh5_create_virtual(nh5_t loc, const char* path, nh5_t type, int rank, const uint64_t* dims,
                                const uint64_t* maxdims, const void* fill, int nsources, const nh5_vsource* src);
NH5API int nh5_layout(nh5_t dset, uint64_t* chunk);    /* returns layout, fills chunk dims */
NH5API int64_t nh5_storage_size(nh5_t dset);

/* ---- attributes */
NH5API int64_t nh5_nattrs(nh5_t node);
NH5API int nh5_attr_name(nh5_t node, int64_t i, char* name, size_t cap);
NH5API nh5_t nh5_attr(nh5_t node, const char* name);  /* use nh5_shape/nh5_type_of/nh5_read */
NH5API int nh5_attr_write(nh5_t node, const char* name, nh5_t type, int rank, const uint64_t* dims, const void* buf);
NH5API int nh5_attr_delete(nh5_t node, const char* name);

/* ---- memory returned by reads of variable-length data */
NH5API int nh5_reclaim(nh5_t type, void* buf, uint64_t n);
NH5API void nh5_free(void* p);

/* ---- tuning and plugins */
NH5API void nh5_set_threads(int n);                   /* 0 = auto */
/* memory for the decoded chunks that each open file keeps (default 64 MiB); 0 keeps none, and every
 * write to a chunk goes to the file at once */
NH5API void nh5_set_cache(uint64_t bytes);
NH5API int nh5_register_filter(int id, const char* name, nh5_filter_fn fn);

#ifdef __cplusplus
}
#endif
#endif
