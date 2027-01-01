/*
 * NeoH5 - HDF5-compatible C API (HDF5 1.10 API level)
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 * API declarations and constants follow HDF5 (notice: LICENSE-HDF5.txt)
 *
 * Source code written for the HDF5 C library compiles against this header
 * unchanged for the functions listed here. All functions are exported with
 * a "neoh5_" prefix and mapped by macros, so NeoH5 can live in a process that
 * also loads the real libhdf5 (e.g. MATLAB) without symbol clashes. Define
 * NEOH5_NO_RENAME to see only the prefixed names.
 *
 * Identifiers are interchangeable with the native API (neoh5.h).
 */
#ifndef NEOH5_HDF5_H
#define NEOH5_HDF5_H

#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#ifndef __cplusplus
    #include <stdbool.h>
#endif
#include "neoh5.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------- basic types */
#define H5_VERS_MAJOR 1
#define H5_VERS_MINOR 10
#define H5_VERS_RELEASE 7
#define H5_VERS_INFO "NeoH5 0.2.0 (HDF5 1.10 API)"
#define H5_VERSION_GE(a,b,c) (((H5_VERS_MAJOR==a) && (H5_VERS_MINOR==b) && (H5_VERS_RELEASE>=c)) || \
                              ((H5_VERS_MAJOR==a) && (H5_VERS_MINOR>b)) || (H5_VERS_MAJOR>a))
#define H5_VERSION_LE(a,b,c) (((H5_VERS_MAJOR==a) && (H5_VERS_MINOR==b) && (H5_VERS_RELEASE<=c)) || \
                              ((H5_VERS_MAJOR==a) && (H5_VERS_MINOR<b)) || (H5_VERS_MAJOR<a))
#define NEOH5_COMPAT 1

typedef int64_t hid_t;
typedef int herr_t;
typedef int htri_t;
typedef bool hbool_t;
typedef uint64_t hsize_t;
typedef int64_t hssize_t;
typedef uint64_t haddr_t;
typedef uint64_t hobj_ref_t;
typedef struct {
    unsigned char __data[12];
} hdset_reg_ref_t;
typedef struct {
    size_t len;
    void* p;
} hvl_t;
typedef int H5Z_filter_t;
typedef uint32_t H5O_msg_crt_idx_t;

#define H5_SIZEOF_HSIZE_T 8
#define H5_SIZEOF_HSSIZE_T 8
#define H5_SIZEOF_HADDR_T 8
#define HADDR_UNDEF ((haddr_t)(int64_t)(-1))
#define HSIZE_UNDEF ((hsize_t)(int64_t)(-1))
#define H5I_INVALID_HID (-1)
#define H5P_DEFAULT ((hid_t)0)
#define H5S_ALL ((hid_t)0)
#define H5S_UNLIMITED ((hsize_t)(int64_t)(-1))
#define H5S_MAX_RANK 32
#define H5E_DEFAULT ((hid_t)0)
#define H5T_VARIABLE ((size_t)(-1))
#define H5O_MAX_CRT_ORDER_IDX 65535
#define HOFFSET(S, M) (offsetof(S, M))

typedef enum { H5_ITER_UNKNOWN = -1, H5_ITER_INC, H5_ITER_DEC, H5_ITER_NATIVE, H5_ITER_N } H5_iter_order_t;
typedef enum { H5_INDEX_UNKNOWN = -1, H5_INDEX_NAME, H5_INDEX_CRT_ORDER, H5_INDEX_N } H5_index_t;
#define H5_ITER_ERROR (-1)
#define H5_ITER_CONT (0)
#define H5_ITER_STOP (1)
typedef struct {
    hsize_t index_size;
    hsize_t heap_size;
} H5_ih_info_t;

/* ------------------------------------------------------------- H5I */
typedef enum { H5I_UNINIT = -2, H5I_BADID = -1, H5I_FILE = 1, H5I_GROUP, H5I_DATATYPE, H5I_DATASPACE,
               H5I_DATASET, H5I_ATTR, H5I_REFERENCE, H5I_VFL, H5I_GENPROP_CLS, H5I_GENPROP_LST,
               H5I_ERROR_CLASS, H5I_ERROR_MSG, H5I_ERROR_STACK, H5I_NTYPES
             } H5I_type_t;

/* ------------------------------------------------------------- H5F */
#define H5F_ACC_RDONLY  0x0000u
#define H5F_ACC_RDWR    0x0001u
#define H5F_ACC_TRUNC   0x0002u
#define H5F_ACC_EXCL    0x0004u
#define H5F_ACC_CREAT   0x0010u
#define H5F_ACC_SWMR_WRITE 0x0020u
#define H5F_ACC_SWMR_READ  0x0040u
#define H5F_ACC_DEFAULT 0xffffu
#define H5F_OBJ_FILE     0x0001u
#define H5F_OBJ_DATASET  0x0002u
#define H5F_OBJ_GROUP    0x0004u
#define H5F_OBJ_DATATYPE 0x0008u
#define H5F_OBJ_ATTR     0x0010u
#define H5F_OBJ_ALL      0x001Fu
#define H5F_OBJ_LOCAL    0x0020u
#define H5F_UNLIMITED    HSIZE_UNDEF
typedef enum { H5F_SCOPE_LOCAL = 0, H5F_SCOPE_GLOBAL = 1 } H5F_scope_t;
typedef enum { H5F_CLOSE_DEFAULT = 0, H5F_CLOSE_WEAK = 1, H5F_CLOSE_SEMI = 2, H5F_CLOSE_STRONG = 3 } H5F_close_degree_t;
typedef enum { H5F_LIBVER_ERROR = -1, H5F_LIBVER_EARLIEST = 0, H5F_LIBVER_V18 = 1, H5F_LIBVER_V110 = 2,
               H5F_LIBVER_V112 = 3, H5F_LIBVER_NBOUNDS
             } H5F_libver_t;
typedef enum { H5F_FSPACE_STRATEGY_FSM_AGGR = 0, H5F_FSPACE_STRATEGY_PAGE = 1, H5F_FSPACE_STRATEGY_AGGR = 2,
               H5F_FSPACE_STRATEGY_NONE = 3, H5F_FSPACE_STRATEGY_NTYPES
             } H5F_fspace_strategy_t;
#define H5F_LIBVER_LATEST H5F_LIBVER_V110

/* ------------------------------------------------------------- H5S */
typedef enum { H5S_NO_CLASS = -1, H5S_SCALAR = 0, H5S_SIMPLE = 1, H5S_NULL = 2 } H5S_class_t;
typedef enum { H5S_SELECT_NOOP = -1, H5S_SELECT_SET = 0, H5S_SELECT_OR, H5S_SELECT_AND, H5S_SELECT_XOR,
               H5S_SELECT_NOTB, H5S_SELECT_NOTA, H5S_SELECT_APPEND, H5S_SELECT_PREPEND, H5S_SELECT_INVALID
             } H5S_seloper_t;
typedef enum { H5S_SEL_ERROR = -1, H5S_SEL_NONE = 0, H5S_SEL_POINTS = 1, H5S_SEL_HYPERSLABS = 2,
               H5S_SEL_ALL = 3, H5S_SEL_N
             } H5S_sel_type;

/* ------------------------------------------------------------- H5T */
typedef enum { H5T_NO_CLASS = -1, H5T_INTEGER = 0, H5T_FLOAT = 1, H5T_TIME = 2, H5T_STRING = 3,
               H5T_BITFIELD = 4, H5T_OPAQUE = 5, H5T_COMPOUND = 6, H5T_REFERENCE = 7, H5T_ENUM = 8,
               H5T_VLEN = 9, H5T_ARRAY = 10, H5T_COMPLEX = 11, H5T_NCLASSES
             } H5T_class_t;
typedef enum { H5T_ORDER_ERROR = -1, H5T_ORDER_LE = 0, H5T_ORDER_BE = 1, H5T_ORDER_VAX = 2,
               H5T_ORDER_MIXED = 3, H5T_ORDER_NONE = 4
             } H5T_order_t;
typedef enum { H5T_SGN_ERROR = -1, H5T_SGN_NONE = 0, H5T_SGN_2 = 1, H5T_NSGN = 2 } H5T_sign_t;
typedef enum { H5T_NORM_ERROR = -1, H5T_NORM_IMPLIED = 0, H5T_NORM_MSBSET = 1, H5T_NORM_NONE = 2 } H5T_norm_t;
typedef enum { H5T_CSET_ERROR = -1, H5T_CSET_ASCII = 0, H5T_CSET_UTF8 = 1 } H5T_cset_t;
#define H5T_NCSET 2
typedef enum { H5T_STR_ERROR = -1, H5T_STR_NULLTERM = 0, H5T_STR_NULLPAD = 1, H5T_STR_SPACEPAD = 2 } H5T_str_t;
#define H5T_NSTR 3
typedef enum { H5T_PAD_ERROR = -1, H5T_PAD_ZERO = 0, H5T_PAD_ONE = 1, H5T_PAD_BACKGROUND = 2 } H5T_pad_t;
typedef enum { H5T_DIR_DEFAULT = 0, H5T_DIR_ASCEND = 1, H5T_DIR_DESCEND = 2 } H5T_direction_t;
#define H5T_OPAQUE_TAG_MAX 256

/* predefined types (permanent identifiers) */
#define NH5_PT(k) ((hid_t)((3LL << 40) | (k)))
#define H5T_NATIVE_SCHAR   NH5_PT(1)
#define H5T_NATIVE_CHAR    NH5_PT(1)
#define H5T_NATIVE_UCHAR   NH5_PT(2)
#define H5T_NATIVE_SHORT   NH5_PT(3)
#define H5T_NATIVE_USHORT  NH5_PT(4)
#define H5T_NATIVE_INT     NH5_PT(5)
#define H5T_NATIVE_UINT    NH5_PT(6)
#define H5T_NATIVE_LONG    NH5_PT(7)
#define H5T_NATIVE_ULONG   NH5_PT(8)
#define H5T_NATIVE_LLONG   NH5_PT(7)
#define H5T_NATIVE_ULLONG  NH5_PT(8)
#define H5T_NATIVE_FLOAT   NH5_PT(9)
#define H5T_NATIVE_DOUBLE  NH5_PT(10)
#define H5T_NATIVE_INT8    NH5_PT(1)
#define H5T_NATIVE_UINT8   NH5_PT(2)
#define H5T_NATIVE_INT16   NH5_PT(3)
#define H5T_NATIVE_UINT16  NH5_PT(4)
#define H5T_NATIVE_INT32   NH5_PT(5)
#define H5T_NATIVE_UINT32  NH5_PT(6)
#define H5T_NATIVE_INT64   NH5_PT(7)
#define H5T_NATIVE_UINT64  NH5_PT(8)
#define H5T_NATIVE_B8      NH5_PT(13)
#define H5T_NATIVE_B16     NH5_PT(14)
#define H5T_NATIVE_B32     NH5_PT(15)
#define H5T_NATIVE_B64     NH5_PT(16)
#define H5T_NATIVE_OPAQUE  NH5_PT(17)
#define H5T_NATIVE_HADDR   NH5_PT(18)
#define H5T_NATIVE_HSIZE   NH5_PT(19)
#define H5T_NATIVE_HSSIZE  NH5_PT(20)
#define H5T_NATIVE_HERR    NH5_PT(21)
#define H5T_NATIVE_HBOOL   NH5_PT(22)
#define H5T_STD_I8LE   NH5_PT(30)
#define H5T_STD_I8BE   NH5_PT(31)
#define H5T_STD_I16LE  NH5_PT(32)
#define H5T_STD_I16BE  NH5_PT(33)
#define H5T_STD_I32LE  NH5_PT(34)
#define H5T_STD_I32BE  NH5_PT(35)
#define H5T_STD_I64LE  NH5_PT(36)
#define H5T_STD_I64BE  NH5_PT(37)
#define H5T_STD_U8LE   NH5_PT(38)
#define H5T_STD_U8BE   NH5_PT(39)
#define H5T_STD_U16LE  NH5_PT(40)
#define H5T_STD_U16BE  NH5_PT(41)
#define H5T_STD_U32LE  NH5_PT(42)
#define H5T_STD_U32BE  NH5_PT(43)
#define H5T_STD_U64LE  NH5_PT(44)
#define H5T_STD_U64BE  NH5_PT(45)
#define H5T_STD_B8LE   NH5_PT(46)
#define H5T_STD_B8BE   NH5_PT(47)
#define H5T_STD_B16LE  NH5_PT(48)
#define H5T_STD_B16BE  NH5_PT(49)
#define H5T_STD_B32LE  NH5_PT(50)
#define H5T_STD_B32BE  NH5_PT(51)
#define H5T_STD_B64LE  NH5_PT(52)
#define H5T_STD_B64BE  NH5_PT(53)
#define H5T_IEEE_F32LE NH5_PT(54)
#define H5T_IEEE_F32BE NH5_PT(55)
#define H5T_IEEE_F64LE NH5_PT(56)
#define H5T_IEEE_F64BE NH5_PT(57)
#define H5T_C_S1       NH5_PT(58)
#define H5T_FORTRAN_S1 NH5_PT(59)
#define H5T_STD_REF_OBJ     NH5_PT(60)
#define H5T_STD_REF_DSETREG NH5_PT(61)
#define H5T_IEEE_F16LE NH5_PT(62)
#define H5T_IEEE_F16BE NH5_PT(63)
#define H5T_INTEL_I8  H5T_STD_I8LE
#define H5T_INTEL_I16 H5T_STD_I16LE
#define H5T_INTEL_I32 H5T_STD_I32LE
#define H5T_INTEL_I64 H5T_STD_I64LE
#define H5T_INTEL_U8  H5T_STD_U8LE
#define H5T_INTEL_U16 H5T_STD_U16LE
#define H5T_INTEL_U32 H5T_STD_U32LE
#define H5T_INTEL_U64 H5T_STD_U64LE
#define H5T_INTEL_F32 H5T_IEEE_F32LE
#define H5T_INTEL_F64 H5T_IEEE_F64LE

/* ------------------------------------------------------------- H5D */
typedef enum { H5D_LAYOUT_ERROR = -1, H5D_COMPACT = 0, H5D_CONTIGUOUS = 1, H5D_CHUNKED = 2,
               H5D_VIRTUAL = 3, H5D_NLAYOUTS = 4
             } H5D_layout_t;
typedef enum { H5D_ALLOC_TIME_ERROR = -1, H5D_ALLOC_TIME_DEFAULT = 0, H5D_ALLOC_TIME_EARLY = 1,
               H5D_ALLOC_TIME_LATE = 2, H5D_ALLOC_TIME_INCR = 3
             } H5D_alloc_time_t;
typedef enum { H5D_SPACE_STATUS_ERROR = -1, H5D_SPACE_STATUS_NOT_ALLOCATED = 0,
               H5D_SPACE_STATUS_PART_ALLOCATED = 1, H5D_SPACE_STATUS_ALLOCATED = 2
             } H5D_space_status_t;
typedef enum { H5D_FILL_TIME_ERROR = -1, H5D_FILL_TIME_ALLOC = 0, H5D_FILL_TIME_NEVER = 1,
               H5D_FILL_TIME_IFSET = 2
             } H5D_fill_time_t;
typedef enum { H5D_FILL_VALUE_ERROR = -1, H5D_FILL_VALUE_UNDEFINED = 0, H5D_FILL_VALUE_DEFAULT = 1,
               H5D_FILL_VALUE_USER_DEFINED = 2
             } H5D_fill_value_t;
#define H5D_CHUNK_DONT_FILTER_PARTIAL_CHUNKS 0x0002u
#define H5D_CHUNK_CACHE_NSLOTS_DEFAULT ((size_t)-1)
#define H5D_CHUNK_CACHE_NBYTES_DEFAULT ((size_t)-1)
#define H5D_CHUNK_CACHE_W0_DEFAULT (-1.0f)
typedef herr_t (*H5D_operator_t)(void* elem, hid_t type_id, unsigned ndim, const hsize_t* point, void* operator_data);

/* ------------------------------------------------------------- H5G / H5L / H5O */
typedef enum { H5G_STORAGE_TYPE_UNKNOWN = -1, H5G_STORAGE_TYPE_SYMBOL_TABLE, H5G_STORAGE_TYPE_COMPACT,
               H5G_STORAGE_TYPE_DENSE
             } H5G_storage_type_t;
typedef struct {
    H5G_storage_type_t storage_type;
    hsize_t nlinks;
    int64_t max_corder;
    hbool_t mounted;
} H5G_info_t;
typedef enum { H5G_UNKNOWN = -1, H5G_GROUP = 0, H5G_DATASET, H5G_TYPE, H5G_LINK, H5G_UDLINK } H5G_obj_t;
typedef struct {
    unsigned long fileno[2];
    unsigned long objno[2];
    unsigned nlink;
    H5G_obj_t type;
    time_t mtime;
    size_t linklen;
    struct {
        hsize_t size, free;
        unsigned nmesgs, nchunks;
    } ohdr;
} H5G_stat_t;
typedef herr_t (*H5G_iterate_t)(hid_t group, const char* name, void* op_data);

typedef enum { H5L_TYPE_ERROR = -1, H5L_TYPE_HARD = 0, H5L_TYPE_SOFT = 1, H5L_TYPE_EXTERNAL = 64,
               H5L_TYPE_MAX = 255
             } H5L_type_t;
#define H5L_SAME_LOC ((hid_t)0)
typedef struct {
    H5L_type_t type;
    hbool_t corder_valid;
    int64_t corder;
    H5T_cset_t cset;
    union {
        haddr_t address;
        size_t val_size;
    } u;
} H5L_info_t;
typedef herr_t (*H5L_iterate_t)(hid_t group, const char* name, const H5L_info_t* info, void* op_data);

typedef enum { H5O_TYPE_UNKNOWN = -1, H5O_TYPE_GROUP, H5O_TYPE_DATASET, H5O_TYPE_NAMED_DATATYPE,
               H5O_TYPE_NTYPES
             } H5O_type_t;
#define H5O_INFO_BASIC     0x0001u
#define H5O_INFO_TIME      0x0002u
#define H5O_INFO_NUM_ATTRS 0x0004u
#define H5O_INFO_HDR       0x0008u
#define H5O_INFO_META_SIZE 0x0010u
#define H5O_INFO_ALL       0x001Fu
#define H5O_COPY_SHALLOW_HIERARCHY_FLAG 0x0001u
#define H5O_COPY_EXPAND_SOFT_LINK_FLAG  0x0002u
#define H5O_COPY_EXPAND_EXT_LINK_FLAG   0x0004u
#define H5O_COPY_EXPAND_REFERENCE_FLAG  0x0008u
#define H5O_COPY_WITHOUT_ATTR_FLAG      0x0010u
#define H5O_COPY_PRESERVE_NULL_FLAG     0x0020u
#define H5O_COPY_MERGE_COMMITTED_DTYPE_FLAG 0x0040u
#define H5O_COPY_ALL 0x007Fu
typedef struct {
    unsigned version, nmesgs, nchunks, flags;
    struct {
        hsize_t total, meta, mesg, free;
    } space;
    struct {
        uint64_t present, shared;
    } mesg;
} H5O_hdr_info_t;
typedef struct {
    unsigned long fileno;
    haddr_t addr;
    H5O_type_t type;
    unsigned rc;
    time_t atime, mtime, ctime, btime;
    hsize_t num_attrs;
    H5O_hdr_info_t hdr;
    struct {
        H5_ih_info_t obj, attr;
    } meta_size;
} H5O_info_t;
typedef herr_t (*H5O_iterate_t)(hid_t obj, const char* name, const H5O_info_t* info, void* op_data);

/* ------------------------------------------------------------- H5A */
typedef struct {
    hbool_t corder_valid;
    H5O_msg_crt_idx_t corder;
    H5T_cset_t cset;
    hsize_t data_size;
} H5A_info_t;
typedef herr_t (*H5A_operator2_t)(hid_t location_id, const char* attr_name, const H5A_info_t* ainfo, void* op_data);
typedef herr_t (*H5A_operator1_t)(hid_t location_id, const char* attr_name, void* operator_data);

/* ------------------------------------------------------------- H5R */
typedef enum { H5R_BADTYPE = -1, H5R_OBJECT = 0, H5R_DATASET_REGION = 1, H5R_MAXTYPE = 2 } H5R_type_t;
#define H5R_OBJ_REF_BUF_SIZE sizeof(haddr_t)
#define H5R_DSET_REG_REF_BUF_SIZE (sizeof(haddr_t) + 4)

/* ------------------------------------------------------------- H5Z */
#define H5Z_FILTER_ERROR (-1)
#define H5Z_FILTER_NONE 0
#define H5Z_FILTER_DEFLATE 1
#define H5Z_FILTER_SHUFFLE 2
#define H5Z_FILTER_FLETCHER32 3
#define H5Z_FILTER_SZIP 4
#define H5Z_FILTER_NBIT 5
#define H5Z_FILTER_SCALEOFFSET 6
#define H5Z_FILTER_RESERVED 256
#define H5Z_FILTER_MAX 65535
#define H5Z_FILTER_ALL 0
#define H5Z_MAX_NFILTERS 32
#define H5Z_FLAG_DEFMASK 0x00ff
#define H5Z_FLAG_MANDATORY 0x0000
#define H5Z_FLAG_OPTIONAL 0x0001
#define H5Z_FLAG_INVMASK 0xff00
#define H5Z_FLAG_REVERSE 0x0100
#define H5Z_FLAG_SKIP_EDC 0x0200
#define H5Z_FILTER_CONFIG_ENCODE_ENABLED 0x0001
#define H5Z_FILTER_CONFIG_DECODE_ENABLED 0x0002
#define H5Z_CLASS_T_VERS 1
typedef enum { H5Z_ERROR_EDC = -1, H5Z_DISABLE_EDC = 0, H5Z_ENABLE_EDC = 1, H5Z_NO_EDC = 2 } H5Z_EDC_t;
typedef enum { H5Z_SO_FLOAT_DSCALE = 0, H5Z_SO_FLOAT_ESCALE = 1, H5Z_SO_INT = 2 } H5Z_SO_scale_type_t;
#define H5Z_SO_INT_MINBITS_DEFAULT 0
typedef htri_t (*H5Z_can_apply_func_t)(hid_t dcpl_id, hid_t type_id, hid_t space_id);
typedef herr_t (*H5Z_set_local_func_t)(hid_t dcpl_id, hid_t type_id, hid_t space_id);
typedef size_t (*H5Z_func_t)(unsigned int flags, size_t cd_nelmts, const unsigned int cd_values[],
                             size_t nbytes, size_t* buf_size, void** buf);
typedef struct H5Z_class2_t {
    int version;
    H5Z_filter_t id;
    unsigned encoder_present;
    unsigned decoder_present;
    const char* name;
    H5Z_can_apply_func_t can_apply;
    H5Z_set_local_func_t set_local;
    H5Z_func_t filter;
} H5Z_class2_t;

/* ------------------------------------------------------------- H5E */
typedef enum { H5E_WALK_UPWARD = 0, H5E_WALK_DOWNWARD = 1 } H5E_direction_t;
typedef enum { H5E_MAJOR, H5E_MINOR } H5E_type_t;
typedef struct H5E_error2_t {
    hid_t cls_id, maj_num, min_num;
    unsigned line;
    const char* func_name;
    const char* file_name;
    const char* desc;
} H5E_error2_t;
typedef herr_t (*H5E_auto2_t)(hid_t estack, void* client_data);
typedef herr_t (*H5E_walk2_t)(unsigned n, const H5E_error2_t* err_desc, void* client_data);
#define H5E_ERR_CLS ((hid_t)((11LL << 40) | 1))

/* ------------------------------------------------------------- H5P classes */
#define NH5_PC(k) ((hid_t)((9LL << 40) | (k)))
#define NH5_PL(k) ((hid_t)((10LL << 40) | (k)))
#define H5P_ROOT              NH5_PC(1)
#define H5P_OBJECT_CREATE     NH5_PC(2)
#define H5P_FILE_CREATE       NH5_PC(3)
#define H5P_FILE_ACCESS       NH5_PC(4)
#define H5P_DATASET_CREATE    NH5_PC(5)
#define H5P_DATASET_ACCESS    NH5_PC(6)
#define H5P_DATASET_XFER      NH5_PC(7)
#define H5P_FILE_MOUNT        NH5_PC(8)
#define H5P_GROUP_CREATE      NH5_PC(9)
#define H5P_GROUP_ACCESS      NH5_PC(10)
#define H5P_DATATYPE_CREATE   NH5_PC(11)
#define H5P_DATATYPE_ACCESS   NH5_PC(12)
#define H5P_STRING_CREATE     NH5_PC(13)
#define H5P_ATTRIBUTE_CREATE  NH5_PC(14)
#define H5P_OBJECT_COPY       NH5_PC(15)
#define H5P_LINK_CREATE       NH5_PC(16)
#define H5P_LINK_ACCESS       NH5_PC(17)
#define H5P_ATTRIBUTE_ACCESS  NH5_PC(18)
#define H5P_FILE_CREATE_DEFAULT    NH5_PL(3)
#define H5P_FILE_ACCESS_DEFAULT    NH5_PL(4)
#define H5P_DATASET_CREATE_DEFAULT NH5_PL(5)
#define H5P_DATASET_ACCESS_DEFAULT NH5_PL(6)
#define H5P_DATASET_XFER_DEFAULT   NH5_PL(7)
#define H5P_FILE_MOUNT_DEFAULT     NH5_PL(8)
#define H5P_GROUP_CREATE_DEFAULT   NH5_PL(9)
#define H5P_GROUP_ACCESS_DEFAULT   NH5_PL(10)
#define H5P_DATATYPE_CREATE_DEFAULT NH5_PL(11)
#define H5P_DATATYPE_ACCESS_DEFAULT NH5_PL(12)
#define H5P_ATTRIBUTE_CREATE_DEFAULT NH5_PL(14)
#define H5P_OBJECT_COPY_DEFAULT    NH5_PL(15)
#define H5P_LINK_CREATE_DEFAULT    NH5_PL(16)
#define H5P_LINK_ACCESS_DEFAULT    NH5_PL(17)
#define H5P_CRT_ORDER_TRACKED 0x0001
#define H5P_CRT_ORDER_INDEXED 0x0002
#define H5FD_SEC2  ((hid_t)((8LL << 40) | 1))
#define H5FD_CORE  ((hid_t)((8LL << 40) | 2))
#define H5FD_STDIO ((hid_t)((8LL << 40) | 3))

/* @@RENAME-BEGIN@@ (generated by tools/genrename.py) */
#ifndef NEOH5_NO_RENAME
#define H5Aclose neoh5_H5Aclose
#define H5Acreate1 neoh5_H5Acreate1
#define H5Acreate2 neoh5_H5Acreate2
#define H5Acreate_by_name neoh5_H5Acreate_by_name
#define H5Adelete neoh5_H5Adelete
#define H5Adelete_by_idx neoh5_H5Adelete_by_idx
#define H5Adelete_by_name neoh5_H5Adelete_by_name
#define H5Aexists neoh5_H5Aexists
#define H5Aexists_by_name neoh5_H5Aexists_by_name
#define H5Aget_create_plist neoh5_H5Aget_create_plist
#define H5Aget_info neoh5_H5Aget_info
#define H5Aget_info_by_idx neoh5_H5Aget_info_by_idx
#define H5Aget_info_by_name neoh5_H5Aget_info_by_name
#define H5Aget_name neoh5_H5Aget_name
#define H5Aget_name_by_idx neoh5_H5Aget_name_by_idx
#define H5Aget_num_attrs neoh5_H5Aget_num_attrs
#define H5Aget_space neoh5_H5Aget_space
#define H5Aget_storage_size neoh5_H5Aget_storage_size
#define H5Aget_type neoh5_H5Aget_type
#define H5Aiterate1 neoh5_H5Aiterate1
#define H5Aiterate2 neoh5_H5Aiterate2
#define H5Aiterate_by_name neoh5_H5Aiterate_by_name
#define H5Aopen neoh5_H5Aopen
#define H5Aopen_by_idx neoh5_H5Aopen_by_idx
#define H5Aopen_by_name neoh5_H5Aopen_by_name
#define H5Aopen_idx neoh5_H5Aopen_idx
#define H5Aopen_name neoh5_H5Aopen_name
#define H5Aread neoh5_H5Aread
#define H5Arename neoh5_H5Arename
#define H5Arename_by_name neoh5_H5Arename_by_name
#define H5Awrite neoh5_H5Awrite
#define H5DSattach_scale neoh5_H5DSattach_scale
#define H5DSdetach_scale neoh5_H5DSdetach_scale
#define H5DSget_label neoh5_H5DSget_label
#define H5DSget_num_scales neoh5_H5DSget_num_scales
#define H5DSget_scale_name neoh5_H5DSget_scale_name
#define H5DSis_attached neoh5_H5DSis_attached
#define H5DSis_scale neoh5_H5DSis_scale
#define H5DSiterate_scales neoh5_H5DSiterate_scales
#define H5DSset_label neoh5_H5DSset_label
#define H5DSset_scale neoh5_H5DSset_scale
#define H5Dclose neoh5_H5Dclose
#define H5Dcreate1 neoh5_H5Dcreate1
#define H5Dcreate2 neoh5_H5Dcreate2
#define H5Dcreate_anon neoh5_H5Dcreate_anon
#define H5Dextend neoh5_H5Dextend
#define H5Dfill neoh5_H5Dfill
#define H5Dflush neoh5_H5Dflush
#define H5Dget_access_plist neoh5_H5Dget_access_plist
#define H5Dget_chunk_info neoh5_H5Dget_chunk_info
#define H5Dget_chunk_info_by_coord neoh5_H5Dget_chunk_info_by_coord
#define H5Dget_chunk_storage_size neoh5_H5Dget_chunk_storage_size
#define H5Dget_create_plist neoh5_H5Dget_create_plist
#define H5Dget_num_chunks neoh5_H5Dget_num_chunks
#define H5Dget_offset neoh5_H5Dget_offset
#define H5Dget_space neoh5_H5Dget_space
#define H5Dget_space_status neoh5_H5Dget_space_status
#define H5Dget_storage_size neoh5_H5Dget_storage_size
#define H5Dget_type neoh5_H5Dget_type
#define H5Diterate neoh5_H5Diterate
#define H5Dopen1 neoh5_H5Dopen1
#define H5Dopen2 neoh5_H5Dopen2
#define H5Dread neoh5_H5Dread
#define H5Dread_chunk neoh5_H5Dread_chunk
#define H5Drefresh neoh5_H5Drefresh
#define H5Dset_extent neoh5_H5Dset_extent
#define H5Dvlen_get_buf_size neoh5_H5Dvlen_get_buf_size
#define H5Dvlen_reclaim neoh5_H5Dvlen_reclaim
#define H5Dwrite neoh5_H5Dwrite
#define H5Dwrite_chunk neoh5_H5Dwrite_chunk
#define H5Eclear2 neoh5_H5Eclear2
#define H5Eclose_stack neoh5_H5Eclose_stack
#define H5Eget_auto2 neoh5_H5Eget_auto2
#define H5Eget_current_stack neoh5_H5Eget_current_stack
#define H5Eget_msg neoh5_H5Eget_msg
#define H5Eget_num neoh5_H5Eget_num
#define H5Eprint2 neoh5_H5Eprint2
#define H5Eset_auto2 neoh5_H5Eset_auto2
#define H5Ewalk2 neoh5_H5Ewalk2
#define H5Fclear_elink_file_cache neoh5_H5Fclear_elink_file_cache
#define H5Fclose neoh5_H5Fclose
#define H5Fcreate neoh5_H5Fcreate
#define H5Fflush neoh5_H5Fflush
#define H5Fget_access_plist neoh5_H5Fget_access_plist
#define H5Fget_create_plist neoh5_H5Fget_create_plist
#define H5Fget_fileno neoh5_H5Fget_fileno
#define H5Fget_filesize neoh5_H5Fget_filesize
#define H5Fget_freespace neoh5_H5Fget_freespace
#define H5Fget_intent neoh5_H5Fget_intent
#define H5Fget_name neoh5_H5Fget_name
#define H5Fget_obj_count neoh5_H5Fget_obj_count
#define H5Fget_obj_ids neoh5_H5Fget_obj_ids
#define H5Fis_accessible neoh5_H5Fis_accessible
#define H5Fis_hdf5 neoh5_H5Fis_hdf5
#define H5Fmount neoh5_H5Fmount
#define H5Fopen neoh5_H5Fopen
#define H5Freopen neoh5_H5Freopen
#define H5Funmount neoh5_H5Funmount
#define H5Gclose neoh5_H5Gclose
#define H5Gcreate1 neoh5_H5Gcreate1
#define H5Gcreate2 neoh5_H5Gcreate2
#define H5Gcreate_anon neoh5_H5Gcreate_anon
#define H5Gflush neoh5_H5Gflush
#define H5Gget_comment neoh5_H5Gget_comment
#define H5Gget_create_plist neoh5_H5Gget_create_plist
#define H5Gget_info neoh5_H5Gget_info
#define H5Gget_info_by_idx neoh5_H5Gget_info_by_idx
#define H5Gget_info_by_name neoh5_H5Gget_info_by_name
#define H5Gget_linkval neoh5_H5Gget_linkval
#define H5Gget_num_objs neoh5_H5Gget_num_objs
#define H5Gget_objinfo neoh5_H5Gget_objinfo
#define H5Gget_objname_by_idx neoh5_H5Gget_objname_by_idx
#define H5Gget_objtype_by_idx neoh5_H5Gget_objtype_by_idx
#define H5Giterate neoh5_H5Giterate
#define H5Glink neoh5_H5Glink
#define H5Glink2 neoh5_H5Glink2
#define H5Gmove neoh5_H5Gmove
#define H5Gmove2 neoh5_H5Gmove2
#define H5Gopen1 neoh5_H5Gopen1
#define H5Gopen2 neoh5_H5Gopen2
#define H5Grefresh neoh5_H5Grefresh
#define H5Gset_comment neoh5_H5Gset_comment
#define H5Gunlink neoh5_H5Gunlink
#define H5Idec_ref neoh5_H5Idec_ref
#define H5Iget_file_id neoh5_H5Iget_file_id
#define H5Iget_name neoh5_H5Iget_name
#define H5Iget_ref neoh5_H5Iget_ref
#define H5Iget_type neoh5_H5Iget_type
#define H5Iinc_ref neoh5_H5Iinc_ref
#define H5Iis_valid neoh5_H5Iis_valid
#define H5Lcopy neoh5_H5Lcopy
#define H5Lcreate_external neoh5_H5Lcreate_external
#define H5Lcreate_hard neoh5_H5Lcreate_hard
#define H5Lcreate_soft neoh5_H5Lcreate_soft
#define H5Ldelete neoh5_H5Ldelete
#define H5Ldelete_by_idx neoh5_H5Ldelete_by_idx
#define H5Lexists neoh5_H5Lexists
#define H5Lget_info neoh5_H5Lget_info
#define H5Lget_info_by_idx neoh5_H5Lget_info_by_idx
#define H5Lget_name_by_idx neoh5_H5Lget_name_by_idx
#define H5Lget_val neoh5_H5Lget_val
#define H5Lget_val_by_idx neoh5_H5Lget_val_by_idx
#define H5Lis_registered neoh5_H5Lis_registered
#define H5Literate neoh5_H5Literate
#define H5Literate_by_name neoh5_H5Literate_by_name
#define H5Lmove neoh5_H5Lmove
#define H5Lunpack_elink_val neoh5_H5Lunpack_elink_val
#define H5Lvisit neoh5_H5Lvisit
#define H5Lvisit_by_name neoh5_H5Lvisit_by_name
#define H5Oclose neoh5_H5Oclose
#define H5Ocopy neoh5_H5Ocopy
#define H5Odecr_refcount neoh5_H5Odecr_refcount
#define H5Oexists_by_name neoh5_H5Oexists_by_name
#define H5Oflush neoh5_H5Oflush
#define H5Oget_comment neoh5_H5Oget_comment
#define H5Oget_comment_by_name neoh5_H5Oget_comment_by_name
#define H5Oget_info neoh5_H5Oget_info
#define H5Oget_info2 neoh5_H5Oget_info2
#define H5Oget_info_by_idx neoh5_H5Oget_info_by_idx
#define H5Oget_info_by_name neoh5_H5Oget_info_by_name
#define H5Oget_info_by_name2 neoh5_H5Oget_info_by_name2
#define H5Oincr_refcount neoh5_H5Oincr_refcount
#define H5Olink neoh5_H5Olink
#define H5Oopen neoh5_H5Oopen
#define H5Oopen_by_addr neoh5_H5Oopen_by_addr
#define H5Oopen_by_idx neoh5_H5Oopen_by_idx
#define H5Orefresh neoh5_H5Orefresh
#define H5Oset_comment neoh5_H5Oset_comment
#define H5Oset_comment_by_name neoh5_H5Oset_comment_by_name
#define H5Ovisit neoh5_H5Ovisit
#define H5Ovisit2 neoh5_H5Ovisit2
#define H5Ovisit_by_name neoh5_H5Ovisit_by_name
#define H5Pall_filters_avail neoh5_H5Pall_filters_avail
#define H5Pclose neoh5_H5Pclose
#define H5Pclose_class neoh5_H5Pclose_class
#define H5Pcopy neoh5_H5Pcopy
#define H5Pcreate neoh5_H5Pcreate
#define H5Pequal neoh5_H5Pequal
#define H5Pfill_value_defined neoh5_H5Pfill_value_defined
#define H5Pget_alignment neoh5_H5Pget_alignment
#define H5Pget_alloc_time neoh5_H5Pget_alloc_time
#define H5Pget_attr_creation_order neoh5_H5Pget_attr_creation_order
#define H5Pget_attr_phase_change neoh5_H5Pget_attr_phase_change
#define H5Pget_buffer neoh5_H5Pget_buffer
#define H5Pget_cache neoh5_H5Pget_cache
#define H5Pget_char_encoding neoh5_H5Pget_char_encoding
#define H5Pget_chunk neoh5_H5Pget_chunk
#define H5Pget_chunk_cache neoh5_H5Pget_chunk_cache
#define H5Pget_chunk_opts neoh5_H5Pget_chunk_opts
#define H5Pget_class neoh5_H5Pget_class
#define H5Pget_class_name neoh5_H5Pget_class_name
#define H5Pget_class_parent neoh5_H5Pget_class_parent
#define H5Pget_copy_object neoh5_H5Pget_copy_object
#define H5Pget_create_intermediate_group neoh5_H5Pget_create_intermediate_group
#define H5Pget_driver neoh5_H5Pget_driver
#define H5Pget_edc_check neoh5_H5Pget_edc_check
#define H5Pget_external_count neoh5_H5Pget_external_count
#define H5Pget_fapl_core neoh5_H5Pget_fapl_core
#define H5Pget_fclose_degree neoh5_H5Pget_fclose_degree
#define H5Pget_fill_time neoh5_H5Pget_fill_time
#define H5Pget_fill_value neoh5_H5Pget_fill_value
#define H5Pget_filter1 neoh5_H5Pget_filter1
#define H5Pget_filter2 neoh5_H5Pget_filter2
#define H5Pget_filter_by_id2 neoh5_H5Pget_filter_by_id2
#define H5Pget_gc_references neoh5_H5Pget_gc_references
#define H5Pget_hyper_vector_size neoh5_H5Pget_hyper_vector_size
#define H5Pget_istore_k neoh5_H5Pget_istore_k
#define H5Pget_layout neoh5_H5Pget_layout
#define H5Pget_libver_bounds neoh5_H5Pget_libver_bounds
#define H5Pget_link_creation_order neoh5_H5Pget_link_creation_order
#define H5Pget_link_phase_change neoh5_H5Pget_link_phase_change
#define H5Pget_meta_block_size neoh5_H5Pget_meta_block_size
#define H5Pget_nfilters neoh5_H5Pget_nfilters
#define H5Pget_nlinks neoh5_H5Pget_nlinks
#define H5Pget_obj_track_times neoh5_H5Pget_obj_track_times
#define H5Pget_sieve_buf_size neoh5_H5Pget_sieve_buf_size
#define H5Pget_sizes neoh5_H5Pget_sizes
#define H5Pget_small_data_block_size neoh5_H5Pget_small_data_block_size
#define H5Pget_sym_k neoh5_H5Pget_sym_k
#define H5Pget_userblock neoh5_H5Pget_userblock
#define H5Pget_version neoh5_H5Pget_version
#define H5Pisa_class neoh5_H5Pisa_class
#define H5Pmodify_filter neoh5_H5Pmodify_filter
#define H5Premove_filter neoh5_H5Premove_filter
#define H5Pset_alignment neoh5_H5Pset_alignment
#define H5Pset_alloc_time neoh5_H5Pset_alloc_time
#define H5Pset_attr_creation_order neoh5_H5Pset_attr_creation_order
#define H5Pset_attr_phase_change neoh5_H5Pset_attr_phase_change
#define H5Pset_buffer neoh5_H5Pset_buffer
#define H5Pset_cache neoh5_H5Pset_cache
#define H5Pset_char_encoding neoh5_H5Pset_char_encoding
#define H5Pset_chunk neoh5_H5Pset_chunk
#define H5Pset_chunk_cache neoh5_H5Pset_chunk_cache
#define H5Pset_chunk_opts neoh5_H5Pset_chunk_opts
#define H5Pset_copy_object neoh5_H5Pset_copy_object
#define H5Pset_create_intermediate_group neoh5_H5Pset_create_intermediate_group
#define H5Pset_deflate neoh5_H5Pset_deflate
#define H5Pset_edc_check neoh5_H5Pset_edc_check
#define H5Pset_elink_prefix neoh5_H5Pset_elink_prefix
#define H5Pset_est_link_info neoh5_H5Pset_est_link_info
#define H5Pset_external neoh5_H5Pset_external
#define H5Pset_fapl_core neoh5_H5Pset_fapl_core
#define H5Pset_fapl_sec2 neoh5_H5Pset_fapl_sec2
#define H5Pset_fapl_stdio neoh5_H5Pset_fapl_stdio
#define H5Pset_fclose_degree neoh5_H5Pset_fclose_degree
#define H5Pset_file_space_strategy neoh5_H5Pset_file_space_strategy
#define H5Pset_fill_time neoh5_H5Pset_fill_time
#define H5Pset_fill_value neoh5_H5Pset_fill_value
#define H5Pset_filter neoh5_H5Pset_filter
#define H5Pset_fletcher32 neoh5_H5Pset_fletcher32
#define H5Pset_gc_references neoh5_H5Pset_gc_references
#define H5Pset_hyper_vector_size neoh5_H5Pset_hyper_vector_size
#define H5Pset_istore_k neoh5_H5Pset_istore_k
#define H5Pset_layout neoh5_H5Pset_layout
#define H5Pset_virtual neoh5_H5Pset_virtual
#define H5Pget_virtual_count neoh5_H5Pget_virtual_count
#define H5Pget_virtual_vspace neoh5_H5Pget_virtual_vspace
#define H5Pget_virtual_srcspace neoh5_H5Pget_virtual_srcspace
#define H5Pget_virtual_filename neoh5_H5Pget_virtual_filename
#define H5Pget_virtual_dsetname neoh5_H5Pget_virtual_dsetname
#define H5Pset_virtual_view neoh5_H5Pset_virtual_view
#define H5Pget_virtual_view neoh5_H5Pget_virtual_view
#define H5Pset_virtual_printf_gap neoh5_H5Pset_virtual_printf_gap
#define H5Pget_virtual_printf_gap neoh5_H5Pget_virtual_printf_gap
#define H5Pset_virtual_prefix neoh5_H5Pset_virtual_prefix
#define H5Pget_virtual_prefix neoh5_H5Pget_virtual_prefix
#define H5Pset_libver_bounds neoh5_H5Pset_libver_bounds
#define H5Pset_link_creation_order neoh5_H5Pset_link_creation_order
#define H5Pset_link_phase_change neoh5_H5Pset_link_phase_change
#define H5Pset_local_heap_size_hint neoh5_H5Pset_local_heap_size_hint
#define H5Pset_meta_block_size neoh5_H5Pset_meta_block_size
#define H5Pset_nbit neoh5_H5Pset_nbit
#define H5Pset_nlinks neoh5_H5Pset_nlinks
#define H5Pset_obj_track_times neoh5_H5Pset_obj_track_times
#define H5Pset_scaleoffset neoh5_H5Pset_scaleoffset
#define H5Pset_shared_mesg_nindexes neoh5_H5Pset_shared_mesg_nindexes
#define H5Pset_shuffle neoh5_H5Pset_shuffle
#define H5Pset_sieve_buf_size neoh5_H5Pset_sieve_buf_size
#define H5Pset_sizes neoh5_H5Pset_sizes
#define H5Pset_small_data_block_size neoh5_H5Pset_small_data_block_size
#define H5Pset_sym_k neoh5_H5Pset_sym_k
#define H5Pset_szip neoh5_H5Pset_szip
#define H5Pset_userblock neoh5_H5Pset_userblock
#define H5Rcreate neoh5_H5Rcreate
#define H5Rdereference1 neoh5_H5Rdereference1
#define H5Rdereference2 neoh5_H5Rdereference2
#define H5Rget_name neoh5_H5Rget_name
#define H5Rget_obj_type1 neoh5_H5Rget_obj_type1
#define H5Rget_obj_type2 neoh5_H5Rget_obj_type2
#define H5Rget_region neoh5_H5Rget_region
#define H5Sclose neoh5_H5Sclose
#define H5Scombine_hyperslab neoh5_H5Scombine_hyperslab
#define H5Scopy neoh5_H5Scopy
#define H5Screate neoh5_H5Screate
#define H5Screate_simple neoh5_H5Screate_simple
#define H5Sextent_copy neoh5_H5Sextent_copy
#define H5Sextent_equal neoh5_H5Sextent_equal
#define H5Sget_regular_hyperslab neoh5_H5Sget_regular_hyperslab
#define H5Sget_select_bounds neoh5_H5Sget_select_bounds
#define H5Sget_select_elem_npoints neoh5_H5Sget_select_elem_npoints
#define H5Sget_select_elem_pointlist neoh5_H5Sget_select_elem_pointlist
#define H5Sget_select_hyper_blocklist neoh5_H5Sget_select_hyper_blocklist
#define H5Sget_select_hyper_nblocks neoh5_H5Sget_select_hyper_nblocks
#define H5Sget_select_npoints neoh5_H5Sget_select_npoints
#define H5Sget_select_type neoh5_H5Sget_select_type
#define H5Sget_simple_extent_dims neoh5_H5Sget_simple_extent_dims
#define H5Sget_simple_extent_ndims neoh5_H5Sget_simple_extent_ndims
#define H5Sget_simple_extent_npoints neoh5_H5Sget_simple_extent_npoints
#define H5Sget_simple_extent_type neoh5_H5Sget_simple_extent_type
#define H5Sis_regular_hyperslab neoh5_H5Sis_regular_hyperslab
#define H5Sis_simple neoh5_H5Sis_simple
#define H5Soffset_simple neoh5_H5Soffset_simple
#define H5Sselect_all neoh5_H5Sselect_all
#define H5Sselect_elements neoh5_H5Sselect_elements
#define H5Sselect_hyperslab neoh5_H5Sselect_hyperslab
#define H5Sselect_none neoh5_H5Sselect_none
#define H5Sselect_shape_same neoh5_H5Sselect_shape_same
#define H5Sselect_valid neoh5_H5Sselect_valid
#define H5Sset_extent_none neoh5_H5Sset_extent_none
#define H5Sset_extent_simple neoh5_H5Sset_extent_simple
#define H5Tarray_create1 neoh5_H5Tarray_create1
#define H5Tarray_create2 neoh5_H5Tarray_create2
#define H5Tclose neoh5_H5Tclose
#define H5Tcommit1 neoh5_H5Tcommit1
#define H5Tcommit2 neoh5_H5Tcommit2
#define H5Tcommit_anon neoh5_H5Tcommit_anon
#define H5Tcommitted neoh5_H5Tcommitted
#define H5Tconvert neoh5_H5Tconvert
#define H5Tcopy neoh5_H5Tcopy
#define H5Tcreate neoh5_H5Tcreate
#define H5Tdecode neoh5_H5Tdecode
#define H5Tdetect_class neoh5_H5Tdetect_class
#define H5Tencode neoh5_H5Tencode
#define H5Tenum_create neoh5_H5Tenum_create
#define H5Tenum_insert neoh5_H5Tenum_insert
#define H5Tenum_nameof neoh5_H5Tenum_nameof
#define H5Tenum_valueof neoh5_H5Tenum_valueof
#define H5Tequal neoh5_H5Tequal
#define H5Tflush neoh5_H5Tflush
#define H5Tget_array_dims1 neoh5_H5Tget_array_dims1
#define H5Tget_array_dims2 neoh5_H5Tget_array_dims2
#define H5Tget_array_ndims neoh5_H5Tget_array_ndims
#define H5Tget_class neoh5_H5Tget_class
#define H5Tget_create_plist neoh5_H5Tget_create_plist
#define H5Tget_cset neoh5_H5Tget_cset
#define H5Tget_ebias neoh5_H5Tget_ebias
#define H5Tget_fields neoh5_H5Tget_fields
#define H5Tget_inpad neoh5_H5Tget_inpad
#define H5Tget_member_class neoh5_H5Tget_member_class
#define H5Tget_member_index neoh5_H5Tget_member_index
#define H5Tget_member_name neoh5_H5Tget_member_name
#define H5Tget_member_offset neoh5_H5Tget_member_offset
#define H5Tget_member_type neoh5_H5Tget_member_type
#define H5Tget_member_value neoh5_H5Tget_member_value
#define H5Tget_native_type neoh5_H5Tget_native_type
#define H5Tget_nmembers neoh5_H5Tget_nmembers
#define H5Tget_norm neoh5_H5Tget_norm
#define H5Tget_offset neoh5_H5Tget_offset
#define H5Tget_order neoh5_H5Tget_order
#define H5Tget_pad neoh5_H5Tget_pad
#define H5Tget_precision neoh5_H5Tget_precision
#define H5Tget_sign neoh5_H5Tget_sign
#define H5Tget_size neoh5_H5Tget_size
#define H5Tget_strpad neoh5_H5Tget_strpad
#define H5Tget_super neoh5_H5Tget_super
#define H5Tget_tag neoh5_H5Tget_tag
#define H5Tinsert neoh5_H5Tinsert
#define H5Tis_variable_str neoh5_H5Tis_variable_str
#define H5Tlock neoh5_H5Tlock
#define H5Topen1 neoh5_H5Topen1
#define H5Topen2 neoh5_H5Topen2
#define H5Tpack neoh5_H5Tpack
#define H5Treclaim neoh5_H5Treclaim
#define H5Trefresh neoh5_H5Trefresh
#define H5Tset_cset neoh5_H5Tset_cset
#define H5Tset_ebias neoh5_H5Tset_ebias
#define H5Tset_fields neoh5_H5Tset_fields
#define H5Tset_inpad neoh5_H5Tset_inpad
#define H5Tset_norm neoh5_H5Tset_norm
#define H5Tset_offset neoh5_H5Tset_offset
#define H5Tset_order neoh5_H5Tset_order
#define H5Tset_pad neoh5_H5Tset_pad
#define H5Tset_precision neoh5_H5Tset_precision
#define H5Tset_sign neoh5_H5Tset_sign
#define H5Tset_size neoh5_H5Tset_size
#define H5Tset_strpad neoh5_H5Tset_strpad
#define H5Tset_tag neoh5_H5Tset_tag
#define H5Tcomplex_create neoh5_H5Tcomplex_create
#define H5Tvlen_create neoh5_H5Tvlen_create
#define H5Zfilter_avail neoh5_H5Zfilter_avail
#define H5Zget_filter_info neoh5_H5Zget_filter_info
#define H5Zregister neoh5_H5Zregister
#define H5Zunregister neoh5_H5Zunregister
#define H5allocate_memory neoh5_H5allocate_memory
#define H5check_version neoh5_H5check_version
#define H5close neoh5_H5close
#define H5dont_atexit neoh5_H5dont_atexit
#define H5free_memory neoh5_H5free_memory
#define H5garbage_collect neoh5_H5garbage_collect
#define H5get_libversion neoh5_H5get_libversion
#define H5is_library_threadsafe neoh5_H5is_library_threadsafe
#define H5open neoh5_H5open
#define H5resize_memory neoh5_H5resize_memory
#define H5set_free_list_limits neoh5_H5set_free_list_limits
#endif
/* @@RENAME-END@@ */

/* ================================================================ functions */
/* H5 */
NH5API herr_t H5open(void);
NH5API herr_t H5close(void);
NH5API herr_t H5dont_atexit(void);
NH5API herr_t H5garbage_collect(void);
NH5API herr_t H5set_free_list_limits(int reg_global_lim, int reg_list_lim, int arr_global_lim, int arr_list_lim, int blk_global_lim, int blk_list_lim);
NH5API herr_t H5get_libversion(unsigned* majnum, unsigned* minnum, unsigned* relnum);
NH5API herr_t H5check_version(unsigned majnum, unsigned minnum, unsigned relnum);
NH5API herr_t H5is_library_threadsafe(hbool_t* is_ts);
NH5API herr_t H5free_memory(void* mem);
NH5API void* H5allocate_memory(size_t size, hbool_t clear);
NH5API void* H5resize_memory(void* mem, size_t size);

/* H5F */
NH5API hid_t H5Fcreate(const char* filename, unsigned flags, hid_t fcpl_id, hid_t fapl_id);
NH5API hid_t H5Fopen(const char* filename, unsigned flags, hid_t fapl_id);
NH5API hid_t H5Freopen(hid_t file_id);
NH5API herr_t H5Fclose(hid_t file_id);
NH5API herr_t H5Fflush(hid_t object_id, H5F_scope_t scope);
NH5API htri_t H5Fis_hdf5(const char* filename);
NH5API htri_t H5Fis_accessible(const char* filename, hid_t fapl_id);
NH5API ssize_t H5Fget_name(hid_t obj_id, char* name, size_t size);
NH5API herr_t H5Fget_filesize(hid_t file_id, hsize_t* size);
NH5API herr_t H5Fget_intent(hid_t file_id, unsigned* intent);
NH5API ssize_t H5Fget_obj_count(hid_t file_id, unsigned types);
NH5API ssize_t H5Fget_obj_ids(hid_t file_id, unsigned types, size_t max_objs, hid_t* obj_id_list);
NH5API hid_t H5Fget_access_plist(hid_t file_id);
NH5API hid_t H5Fget_create_plist(hid_t file_id);
NH5API hssize_t H5Fget_freespace(hid_t file_id);
NH5API herr_t H5Fmount(hid_t loc, const char* name, hid_t child, hid_t plist);
NH5API herr_t H5Funmount(hid_t loc, const char* name);
NH5API herr_t H5Fclear_elink_file_cache(hid_t file_id);
NH5API herr_t H5Fget_fileno(hid_t file_id, unsigned long* fileno);

/* H5G */
NH5API hid_t H5Gcreate2(hid_t loc_id, const char* name, hid_t lcpl_id, hid_t gcpl_id, hid_t gapl_id);
NH5API hid_t H5Gcreate1(hid_t loc_id, const char* name, size_t size_hint);
NH5API hid_t H5Gcreate_anon(hid_t loc_id, hid_t gcpl_id, hid_t gapl_id);
NH5API hid_t H5Gopen2(hid_t loc_id, const char* name, hid_t gapl_id);
NH5API hid_t H5Gopen1(hid_t loc_id, const char* name);
NH5API herr_t H5Gclose(hid_t group_id);
NH5API herr_t H5Gflush(hid_t group_id);
NH5API herr_t H5Grefresh(hid_t group_id);
NH5API hid_t H5Gget_create_plist(hid_t group_id);
NH5API herr_t H5Gget_info(hid_t loc_id, H5G_info_t* ginfo);
NH5API herr_t H5Gget_info_by_name(hid_t loc_id, const char* name, H5G_info_t* ginfo, hid_t lapl_id);
NH5API herr_t H5Gget_info_by_idx(hid_t loc_id, const char* group_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, H5G_info_t* ginfo, hid_t lapl_id);
NH5API herr_t H5Gget_num_objs(hid_t loc_id, hsize_t* num_objs);
NH5API ssize_t H5Gget_objname_by_idx(hid_t loc_id, hsize_t idx, char* name, size_t size);
NH5API H5G_obj_t H5Gget_objtype_by_idx(hid_t loc_id, hsize_t idx);
NH5API herr_t H5Gget_objinfo(hid_t loc_id, const char* name, hbool_t follow_link, H5G_stat_t* statbuf);
NH5API herr_t H5Giterate(hid_t loc_id, const char* name, int* idx, H5G_iterate_t op, void* op_data);
NH5API herr_t H5Glink(hid_t cur_loc_id, H5L_type_t type, const char* cur_name, const char* new_name);
NH5API herr_t H5Glink2(hid_t cur_loc_id, const char* cur_name, H5L_type_t type, hid_t new_loc_id, const char* new_name);
NH5API herr_t H5Gunlink(hid_t loc_id, const char* name);
NH5API herr_t H5Gmove(hid_t src_loc_id, const char* src_name, const char* dst_name);
NH5API herr_t H5Gmove2(hid_t src_loc_id, const char* src_name, hid_t dst_loc_id, const char* dst_name);
NH5API herr_t H5Gget_linkval(hid_t loc_id, const char* name, size_t size, char* buf);
NH5API herr_t H5Gset_comment(hid_t loc_id, const char* name, const char* comment);
NH5API int H5Gget_comment(hid_t loc_id, const char* name, size_t bufsize, char* buf);

/* H5D */
NH5API hid_t H5Dcreate2(hid_t loc_id, const char* name, hid_t type_id, hid_t space_id, hid_t lcpl_id, hid_t dcpl_id, hid_t dapl_id);
NH5API hid_t H5Dcreate1(hid_t loc_id, const char* name, hid_t type_id, hid_t space_id, hid_t dcpl_id);
NH5API hid_t H5Dcreate_anon(hid_t loc_id, hid_t type_id, hid_t space_id, hid_t dcpl_id, hid_t dapl_id);
NH5API hid_t H5Dopen2(hid_t loc_id, const char* name, hid_t dapl_id);
NH5API hid_t H5Dopen1(hid_t loc_id, const char* name);
NH5API herr_t H5Dclose(hid_t dset_id);
NH5API herr_t H5Dread(hid_t dset_id, hid_t mem_type_id, hid_t mem_space_id, hid_t file_space_id, hid_t plist_id, void* buf);
NH5API herr_t H5Dwrite(hid_t dset_id, hid_t mem_type_id, hid_t mem_space_id, hid_t file_space_id, hid_t plist_id, const void* buf);
NH5API hid_t H5Dget_space(hid_t dset_id);
NH5API herr_t H5Dget_space_status(hid_t dset_id, H5D_space_status_t* allocation);
NH5API hid_t H5Dget_type(hid_t dset_id);
NH5API hid_t H5Dget_create_plist(hid_t dset_id);
NH5API hid_t H5Dget_access_plist(hid_t dset_id);
NH5API hsize_t H5Dget_storage_size(hid_t dset_id);
NH5API haddr_t H5Dget_offset(hid_t dset_id);
NH5API herr_t H5Dset_extent(hid_t dset_id, const hsize_t size[]);
NH5API herr_t H5Dextend(hid_t dset_id, const hsize_t size[]);
NH5API herr_t H5Dvlen_reclaim(hid_t type_id, hid_t space_id, hid_t plist_id, void* buf);
NH5API herr_t H5Treclaim(hid_t type_id, hid_t space_id, hid_t plist_id, void* buf);
NH5API herr_t H5Dvlen_get_buf_size(hid_t dataset_id, hid_t type_id, hid_t space_id, hsize_t* size);
NH5API herr_t H5Dfill(const void* fill, hid_t fill_type, void* buf, hid_t buf_type, hid_t space);
NH5API herr_t H5Diterate(void* buf, hid_t type_id, hid_t space_id, H5D_operator_t op, void* operator_data);
NH5API herr_t H5Dflush(hid_t dset_id);
NH5API herr_t H5Drefresh(hid_t dset_id);
NH5API herr_t H5Dget_num_chunks(hid_t dset_id, hid_t fspace_id, hsize_t* nchunks);
NH5API herr_t H5Dget_chunk_info(hid_t dset_id, hid_t fspace_id, hsize_t chk_idx, hsize_t* offset, unsigned* filter_mask, haddr_t* addr, hsize_t* size);
NH5API herr_t H5Dget_chunk_info_by_coord(hid_t dset_id, const hsize_t* offset, unsigned* filter_mask, haddr_t* addr, hsize_t* size);
NH5API herr_t H5Dget_chunk_storage_size(hid_t dset_id, const hsize_t* offset, hsize_t* chunk_bytes);
NH5API herr_t H5Dread_chunk(hid_t dset_id, hid_t dxpl_id, const hsize_t* offset, uint32_t* filters, void* buf);
NH5API herr_t H5Dwrite_chunk(hid_t dset_id, hid_t dxpl_id, uint32_t filters, const hsize_t* offset, size_t data_size, const void* buf);

/* H5S */
NH5API hid_t H5Screate(H5S_class_t type);
NH5API hid_t H5Screate_simple(int rank, const hsize_t dims[], const hsize_t maxdims[]);
NH5API herr_t H5Sclose(hid_t space_id);
NH5API hid_t H5Scopy(hid_t space_id);
NH5API herr_t H5Sset_extent_simple(hid_t space_id, int rank, const hsize_t dims[], const hsize_t max[]);
NH5API herr_t H5Sset_extent_none(hid_t space_id);
NH5API herr_t H5Sextent_copy(hid_t dst_id, hid_t src_id);
NH5API htri_t H5Sextent_equal(hid_t sid1, hid_t sid2);
NH5API int H5Sget_simple_extent_ndims(hid_t space_id);
NH5API int H5Sget_simple_extent_dims(hid_t space_id, hsize_t dims[], hsize_t maxdims[]);
NH5API hssize_t H5Sget_simple_extent_npoints(hid_t space_id);
NH5API H5S_class_t H5Sget_simple_extent_type(hid_t space_id);
NH5API htri_t H5Sis_simple(hid_t space_id);
NH5API herr_t H5Soffset_simple(hid_t space_id, const hssize_t* offset);
NH5API herr_t H5Sselect_all(hid_t spaceid);
NH5API herr_t H5Sselect_none(hid_t spaceid);
NH5API htri_t H5Sselect_valid(hid_t spaceid);
NH5API herr_t H5Sselect_hyperslab(hid_t space_id, H5S_seloper_t op, const hsize_t start[], const hsize_t stride[], const hsize_t count[], const hsize_t block[]);
NH5API hid_t H5Scombine_hyperslab(hid_t space_id, H5S_seloper_t op, const hsize_t start[], const hsize_t stride[], const hsize_t count[], const hsize_t block[]);
NH5API herr_t H5Sselect_elements(hid_t space_id, H5S_seloper_t op, size_t num_elem, const hsize_t* coord);
NH5API hssize_t H5Sget_select_npoints(hid_t spaceid);
NH5API H5S_sel_type H5Sget_select_type(hid_t spaceid);
NH5API herr_t H5Sget_select_bounds(hid_t spaceid, hsize_t start[], hsize_t end[]);
NH5API hssize_t H5Sget_select_hyper_nblocks(hid_t spaceid);
NH5API herr_t H5Sget_select_hyper_blocklist(hid_t spaceid, hsize_t startblock, hsize_t numblocks, hsize_t buf[]);
NH5API hssize_t H5Sget_select_elem_npoints(hid_t spaceid);
NH5API herr_t H5Sget_select_elem_pointlist(hid_t spaceid, hsize_t startpoint, hsize_t numpoints, hsize_t buf[]);
NH5API htri_t H5Sis_regular_hyperslab(hid_t spaceid);
NH5API htri_t H5Sget_regular_hyperslab(hid_t spaceid, hsize_t start[], hsize_t stride[], hsize_t count[], hsize_t block[]);
NH5API htri_t H5Sselect_shape_same(hid_t space1_id, hid_t space2_id);

/* H5T */
NH5API hid_t H5Tcreate(H5T_class_t type, size_t size);
NH5API hid_t H5Tcopy(hid_t type_id);
NH5API herr_t H5Tclose(hid_t type_id);
NH5API htri_t H5Tequal(hid_t type1_id, hid_t type2_id);
NH5API herr_t H5Tlock(hid_t type_id);
NH5API H5T_class_t H5Tget_class(hid_t type_id);
NH5API htri_t H5Tdetect_class(hid_t type_id, H5T_class_t cls);
NH5API size_t H5Tget_size(hid_t type_id);
NH5API herr_t H5Tset_size(hid_t type_id, size_t size);
NH5API H5T_order_t H5Tget_order(hid_t type_id);
NH5API herr_t H5Tset_order(hid_t type_id, H5T_order_t order);
NH5API size_t H5Tget_precision(hid_t type_id);
NH5API herr_t H5Tset_precision(hid_t type_id, size_t prec);
NH5API int H5Tget_offset(hid_t type_id);
NH5API herr_t H5Tset_offset(hid_t type_id, size_t offset);
NH5API herr_t H5Tget_pad(hid_t type_id, H5T_pad_t* lsb, H5T_pad_t* msb);
NH5API herr_t H5Tset_pad(hid_t type_id, H5T_pad_t lsb, H5T_pad_t msb);
NH5API H5T_sign_t H5Tget_sign(hid_t type_id);
NH5API herr_t H5Tset_sign(hid_t type_id, H5T_sign_t sign);
NH5API herr_t H5Tget_fields(hid_t type_id, size_t* spos, size_t* epos, size_t* esize, size_t* mpos, size_t* msize);
NH5API herr_t H5Tset_fields(hid_t type_id, size_t spos, size_t epos, size_t esize, size_t mpos, size_t msize);
NH5API size_t H5Tget_ebias(hid_t type_id);
NH5API herr_t H5Tset_ebias(hid_t type_id, size_t ebias);
NH5API H5T_norm_t H5Tget_norm(hid_t type_id);
NH5API herr_t H5Tset_norm(hid_t type_id, H5T_norm_t norm);
NH5API H5T_pad_t H5Tget_inpad(hid_t type_id);
NH5API herr_t H5Tset_inpad(hid_t type_id, H5T_pad_t pad);
NH5API H5T_cset_t H5Tget_cset(hid_t type_id);
NH5API herr_t H5Tset_cset(hid_t type_id, H5T_cset_t cset);
NH5API H5T_str_t H5Tget_strpad(hid_t type_id);
NH5API herr_t H5Tset_strpad(hid_t type_id, H5T_str_t strpad);
NH5API htri_t H5Tis_variable_str(hid_t type_id);
NH5API int H5Tget_nmembers(hid_t type_id);
NH5API H5T_class_t H5Tget_member_class(hid_t type_id, unsigned membno);
NH5API char* H5Tget_member_name(hid_t type_id, unsigned membno);
NH5API int H5Tget_member_index(hid_t type_id, const char* name);
NH5API size_t H5Tget_member_offset(hid_t type_id, unsigned membno);
NH5API hid_t H5Tget_member_type(hid_t type_id, unsigned membno);
NH5API herr_t H5Tget_member_value(hid_t type_id, unsigned membno, void* value);
NH5API herr_t H5Tinsert(hid_t parent_id, const char* name, size_t offset, hid_t member_id);
NH5API herr_t H5Tpack(hid_t type_id);
NH5API hid_t H5Tenum_create(hid_t base_id);
NH5API herr_t H5Tenum_insert(hid_t type, const char* name, const void* value);
NH5API herr_t H5Tenum_nameof(hid_t type, const void* value, char* name, size_t size);
NH5API herr_t H5Tenum_valueof(hid_t type, const char* name, void* value);
NH5API hid_t H5Tarray_create2(hid_t base_id, unsigned ndims, const hsize_t dim[]);
NH5API hid_t H5Tarray_create1(hid_t base_id, int ndims, const hsize_t dim[], const int perm[]);
NH5API int H5Tget_array_ndims(hid_t type_id);
NH5API int H5Tget_array_dims2(hid_t type_id, hsize_t dims[]);
NH5API int H5Tget_array_dims1(hid_t type_id, hsize_t dims[], int perm[]);
NH5API hid_t H5Tvlen_create(hid_t base_id);
NH5API hid_t H5Tcomplex_create(hid_t base_id);          /* from the HDF5 2.0 API */
NH5API hid_t H5Tget_super(hid_t type);
NH5API hid_t H5Tget_native_type(hid_t type_id, H5T_direction_t direction);
NH5API herr_t H5Tcommit2(hid_t loc_id, const char* name, hid_t type_id, hid_t lcpl_id, hid_t tcpl_id, hid_t tapl_id);
NH5API herr_t H5Tcommit1(hid_t loc_id, const char* name, hid_t type_id);
NH5API herr_t H5Tcommit_anon(hid_t loc_id, hid_t type_id, hid_t tcpl_id, hid_t tapl_id);
NH5API htri_t H5Tcommitted(hid_t type_id);
NH5API hid_t H5Topen2(hid_t loc_id, const char* name, hid_t tapl_id);
NH5API hid_t H5Topen1(hid_t loc_id, const char* name);
NH5API hid_t H5Tget_create_plist(hid_t type_id);
NH5API herr_t H5Tflush(hid_t type_id);
NH5API herr_t H5Trefresh(hid_t type_id);
NH5API herr_t H5Tset_tag(hid_t type, const char* tag);
NH5API char* H5Tget_tag(hid_t type);
NH5API herr_t H5Tconvert(hid_t src_id, hid_t dst_id, size_t nelmts, void* buf, void* background, hid_t plist_id);
NH5API herr_t H5Tencode(hid_t obj_id, void* buf, size_t* nalloc);
NH5API hid_t H5Tdecode(const void* buf);

/* H5A */
NH5API hid_t H5Acreate2(hid_t loc_id, const char* attr_name, hid_t type_id, hid_t space_id, hid_t acpl_id, hid_t aapl_id);
NH5API hid_t H5Acreate1(hid_t loc_id, const char* name, hid_t type_id, hid_t space_id, hid_t acpl_id);
NH5API hid_t H5Acreate_by_name(hid_t loc_id, const char* obj_name, const char* attr_name, hid_t type_id, hid_t space_id, hid_t acpl_id, hid_t aapl_id, hid_t lapl_id);
NH5API hid_t H5Aopen(hid_t obj_id, const char* attr_name, hid_t aapl_id);
NH5API hid_t H5Aopen_by_name(hid_t loc_id, const char* obj_name, const char* attr_name, hid_t aapl_id, hid_t lapl_id);
NH5API hid_t H5Aopen_by_idx(hid_t loc_id, const char* obj_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, hid_t aapl_id, hid_t lapl_id);
NH5API hid_t H5Aopen_name(hid_t loc_id, const char* name);
NH5API hid_t H5Aopen_idx(hid_t loc_id, unsigned idx);
NH5API herr_t H5Aclose(hid_t attr_id);
NH5API herr_t H5Aread(hid_t attr_id, hid_t type_id, void* buf);
NH5API herr_t H5Awrite(hid_t attr_id, hid_t type_id, const void* buf);
NH5API ssize_t H5Aget_name(hid_t attr_id, size_t buf_size, char* buf);
NH5API ssize_t H5Aget_name_by_idx(hid_t loc_id, const char* obj_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, char* name, size_t size, hid_t lapl_id);
NH5API hid_t H5Aget_space(hid_t attr_id);
NH5API hid_t H5Aget_type(hid_t attr_id);
NH5API hid_t H5Aget_create_plist(hid_t attr_id);
NH5API herr_t H5Aget_info(hid_t attr_id, H5A_info_t* ainfo);
NH5API herr_t H5Aget_info_by_name(hid_t loc_id, const char* obj_name, const char* attr_name, H5A_info_t* ainfo, hid_t lapl_id);
NH5API herr_t H5Aget_info_by_idx(hid_t loc_id, const char* obj_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, H5A_info_t* ainfo, hid_t lapl_id);
NH5API int H5Aget_num_attrs(hid_t loc_id);
NH5API hsize_t H5Aget_storage_size(hid_t attr_id);
NH5API herr_t H5Aiterate2(hid_t loc_id, H5_index_t idx_type, H5_iter_order_t order, hsize_t* idx, H5A_operator2_t op, void* op_data);
NH5API herr_t H5Aiterate_by_name(hid_t loc_id, const char* obj_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t* idx, H5A_operator2_t op, void* op_data, hid_t lapd_id);
NH5API herr_t H5Aiterate1(hid_t loc_id, unsigned* attr_num, H5A_operator1_t op, void* op_data);
NH5API herr_t H5Adelete(hid_t loc_id, const char* name);
NH5API herr_t H5Adelete_by_name(hid_t loc_id, const char* obj_name, const char* attr_name, hid_t lapl_id);
NH5API herr_t H5Adelete_by_idx(hid_t loc_id, const char* obj_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, hid_t lapl_id);
NH5API htri_t H5Aexists(hid_t obj_id, const char* attr_name);
NH5API htri_t H5Aexists_by_name(hid_t obj_id, const char* obj_name, const char* attr_name, hid_t lapl_id);
NH5API herr_t H5Arename(hid_t loc_id, const char* old_name, const char* new_name);
NH5API herr_t H5Arename_by_name(hid_t loc_id, const char* obj_name, const char* old_attr_name, const char* new_attr_name, hid_t lapl_id);

/* H5L */
NH5API herr_t H5Lcreate_hard(hid_t cur_loc, const char* cur_name, hid_t dst_loc, const char* dst_name, hid_t lcpl_id, hid_t lapl_id);
NH5API herr_t H5Lcreate_soft(const char* link_target, hid_t link_loc_id, const char* link_name, hid_t lcpl_id, hid_t lapl_id);
NH5API herr_t H5Lcreate_external(const char* file_name, const char* obj_name, hid_t link_loc_id, const char* link_name, hid_t lcpl_id, hid_t lapl_id);
NH5API herr_t H5Ldelete(hid_t loc_id, const char* name, hid_t lapl_id);
NH5API herr_t H5Ldelete_by_idx(hid_t loc_id, const char* group_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, hid_t lapl_id);
NH5API htri_t H5Lexists(hid_t loc_id, const char* name, hid_t lapl_id);
NH5API herr_t H5Lget_info(hid_t loc_id, const char* name, H5L_info_t* linfo, hid_t lapl_id);
NH5API herr_t H5Lget_info_by_idx(hid_t loc_id, const char* group_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, H5L_info_t* linfo, hid_t lapl_id);
NH5API ssize_t H5Lget_name_by_idx(hid_t loc_id, const char* group_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, char* name, size_t size, hid_t lapl_id);
NH5API herr_t H5Lget_val(hid_t loc_id, const char* name, void* buf, size_t size, hid_t lapl_id);
NH5API herr_t H5Lget_val_by_idx(hid_t loc_id, const char* group_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, void* buf, size_t size, hid_t lapl_id);
NH5API herr_t H5Lunpack_elink_val(const void* ext_linkval, size_t link_size, unsigned* flags, const char** filename, const char** obj_path);
NH5API herr_t H5Literate(hid_t grp_id, H5_index_t idx_type, H5_iter_order_t order, hsize_t* idx, H5L_iterate_t op, void* op_data);
NH5API herr_t H5Literate_by_name(hid_t loc_id, const char* group_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t* idx, H5L_iterate_t op, void* op_data, hid_t lapl_id);
NH5API herr_t H5Lvisit(hid_t grp_id, H5_index_t idx_type, H5_iter_order_t order, H5L_iterate_t op, void* op_data);
NH5API herr_t H5Lvisit_by_name(hid_t loc_id, const char* group_name, H5_index_t idx_type, H5_iter_order_t order, H5L_iterate_t op, void* op_data, hid_t lapl_id);
NH5API herr_t H5Lmove(hid_t src_loc, const char* src_name, hid_t dst_loc, const char* dst_name, hid_t lcpl_id, hid_t lapl_id);
NH5API herr_t H5Lcopy(hid_t src_loc, const char* src_name, hid_t dst_loc, const char* dst_name, hid_t lcpl_id, hid_t lapl_id);
NH5API htri_t H5Lis_registered(int id);

/* H5O */
NH5API hid_t H5Oopen(hid_t loc_id, const char* name, hid_t lapl_id);
NH5API hid_t H5Oopen_by_addr(hid_t loc_id, haddr_t addr);
NH5API hid_t H5Oopen_by_idx(hid_t loc_id, const char* group_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, hid_t lapl_id);
NH5API herr_t H5Oclose(hid_t object_id);
NH5API htri_t H5Oexists_by_name(hid_t loc_id, const char* name, hid_t lapl_id);
NH5API herr_t H5Oget_info(hid_t loc_id, H5O_info_t* oinfo);
NH5API herr_t H5Oget_info2(hid_t loc_id, H5O_info_t* oinfo, unsigned fields);
NH5API herr_t H5Oget_info_by_name(hid_t loc_id, const char* name, H5O_info_t* oinfo, hid_t lapl_id);
NH5API herr_t H5Oget_info_by_name2(hid_t loc_id, const char* name, H5O_info_t* oinfo, unsigned fields, hid_t lapl_id);
NH5API herr_t H5Oget_info_by_idx(hid_t loc_id, const char* group_name, H5_index_t idx_type, H5_iter_order_t order, hsize_t n, H5O_info_t* oinfo, hid_t lapl_id);
NH5API herr_t H5Olink(hid_t obj_id, hid_t new_loc_id, const char* new_name, hid_t lcpl_id, hid_t lapl_id);
NH5API herr_t H5Ocopy(hid_t src_loc_id, const char* src_name, hid_t dst_loc_id, const char* dst_name, hid_t ocpypl_id, hid_t lcpl_id);
NH5API herr_t H5Ovisit(hid_t obj_id, H5_index_t idx_type, H5_iter_order_t order, H5O_iterate_t op, void* op_data);
NH5API herr_t H5Ovisit2(hid_t obj_id, H5_index_t idx_type, H5_iter_order_t order, H5O_iterate_t op, void* op_data, unsigned fields);
NH5API herr_t H5Ovisit_by_name(hid_t loc_id, const char* obj_name, H5_index_t idx_type, H5_iter_order_t order, H5O_iterate_t op, void* op_data, hid_t lapl_id);
NH5API herr_t H5Oset_comment(hid_t obj_id, const char* comment);
NH5API herr_t H5Oset_comment_by_name(hid_t loc_id, const char* name, const char* comment, hid_t lapl_id);
NH5API ssize_t H5Oget_comment(hid_t obj_id, char* comment, size_t bufsize);
NH5API ssize_t H5Oget_comment_by_name(hid_t loc_id, const char* name, char* comment, size_t bufsize, hid_t lapl_id);
NH5API herr_t H5Oincr_refcount(hid_t object_id);
NH5API herr_t H5Odecr_refcount(hid_t object_id);
NH5API herr_t H5Oflush(hid_t obj_id);
NH5API herr_t H5Orefresh(hid_t oid);

/* H5I */
NH5API H5I_type_t H5Iget_type(hid_t id);
NH5API ssize_t H5Iget_name(hid_t id, char* name, size_t size);
NH5API hid_t H5Iget_file_id(hid_t id);
NH5API int H5Iinc_ref(hid_t id);
NH5API int H5Idec_ref(hid_t id);
NH5API int H5Iget_ref(hid_t id);
NH5API htri_t H5Iis_valid(hid_t id);

/* H5P */
NH5API hid_t H5Pcreate(hid_t cls_id);
NH5API herr_t H5Pclose(hid_t plist_id);
NH5API hid_t H5Pcopy(hid_t plist_id);
NH5API hid_t H5Pget_class(hid_t plist_id);
NH5API char* H5Pget_class_name(hid_t pclass_id);
NH5API hid_t H5Pget_class_parent(hid_t pclass_id);
NH5API htri_t H5Pequal(hid_t id1, hid_t id2);
NH5API htri_t H5Pisa_class(hid_t plist_id, hid_t pclass_id);
NH5API herr_t H5Pclose_class(hid_t plist_id);
NH5API herr_t H5Pset_userblock(hid_t plist_id, hsize_t size);
NH5API herr_t H5Pget_userblock(hid_t plist_id, hsize_t* size);
NH5API herr_t H5Pset_sizes(hid_t plist_id, size_t sizeof_addr, size_t sizeof_size);
NH5API herr_t H5Pget_sizes(hid_t plist_id, size_t* sizeof_addr, size_t* sizeof_size);
NH5API herr_t H5Pset_sym_k(hid_t plist_id, unsigned ik, unsigned lk);
NH5API herr_t H5Pget_sym_k(hid_t plist_id, unsigned* ik, unsigned* lk);
NH5API herr_t H5Pset_istore_k(hid_t plist_id, unsigned ik);
NH5API herr_t H5Pget_istore_k(hid_t plist_id, unsigned* ik);
NH5API herr_t H5Pget_version(hid_t plist_id, unsigned* boot, unsigned* freelist, unsigned* stab, unsigned* shhdr);
NH5API herr_t H5Pset_shared_mesg_nindexes(hid_t plist_id, unsigned nindexes);
NH5API herr_t H5Pset_file_space_strategy(hid_t plist_id, H5F_fspace_strategy_t strategy, hbool_t persist, hsize_t threshold);
NH5API herr_t H5Pset_fapl_sec2(hid_t fapl_id);
NH5API herr_t H5Pset_fapl_stdio(hid_t fapl_id);
NH5API herr_t H5Pset_fapl_core(hid_t fapl_id, size_t increment, hbool_t backing_store);
NH5API herr_t H5Pget_fapl_core(hid_t fapl_id, size_t* increment, hbool_t* backing_store);
NH5API hid_t H5Pget_driver(hid_t plist_id);
NH5API herr_t H5Pset_libver_bounds(hid_t plist_id, H5F_libver_t low, H5F_libver_t high);
NH5API herr_t H5Pget_libver_bounds(hid_t plist_id, H5F_libver_t* low, H5F_libver_t* high);
NH5API herr_t H5Pset_fclose_degree(hid_t fapl_id, H5F_close_degree_t degree);
NH5API herr_t H5Pget_fclose_degree(hid_t fapl_id, H5F_close_degree_t* degree);
NH5API herr_t H5Pset_cache(hid_t plist_id, int mdc_nelmts, size_t rdcc_nslots, size_t rdcc_nbytes, double rdcc_w0);
NH5API herr_t H5Pget_cache(hid_t plist_id, int* mdc_nelmts, size_t* rdcc_nslots, size_t* rdcc_nbytes, double* rdcc_w0);
NH5API herr_t H5Pset_chunk_cache(hid_t dapl_id, size_t rdcc_nslots, size_t rdcc_nbytes, double rdcc_w0);
NH5API herr_t H5Pget_chunk_cache(hid_t dapl_id, size_t* rdcc_nslots, size_t* rdcc_nbytes, double* rdcc_w0);
NH5API herr_t H5Pset_sieve_buf_size(hid_t fapl_id, size_t size);
NH5API herr_t H5Pget_sieve_buf_size(hid_t fapl_id, size_t* size);
NH5API herr_t H5Pset_alignment(hid_t fapl_id, hsize_t threshold, hsize_t alignment);
NH5API herr_t H5Pget_alignment(hid_t fapl_id, hsize_t* threshold, hsize_t* alignment);
NH5API herr_t H5Pset_meta_block_size(hid_t fapl_id, hsize_t size);
NH5API herr_t H5Pget_meta_block_size(hid_t fapl_id, hsize_t* size);
NH5API herr_t H5Pset_small_data_block_size(hid_t fapl_id, hsize_t size);
NH5API herr_t H5Pget_small_data_block_size(hid_t fapl_id, hsize_t* size);
NH5API herr_t H5Pset_gc_references(hid_t fapl_id, unsigned gc_ref);
NH5API herr_t H5Pget_gc_references(hid_t fapl_id, unsigned* gc_ref);
NH5API herr_t H5Pset_buffer(hid_t plist_id, size_t size, void* tconv, void* bkg);
NH5API size_t H5Pget_buffer(hid_t plist_id, void** tconv, void** bkg);
NH5API herr_t H5Pset_edc_check(hid_t plist_id, H5Z_EDC_t check);
NH5API H5Z_EDC_t H5Pget_edc_check(hid_t plist_id);
NH5API herr_t H5Pset_hyper_vector_size(hid_t fapl_id, size_t size);
NH5API herr_t H5Pget_hyper_vector_size(hid_t fapl_id, size_t* size);
NH5API herr_t H5Pset_create_intermediate_group(hid_t plist_id, unsigned crt_intmd);
NH5API herr_t H5Pget_create_intermediate_group(hid_t plist_id, unsigned* crt_intmd);
NH5API herr_t H5Pset_char_encoding(hid_t plist_id, H5T_cset_t encoding);
NH5API herr_t H5Pget_char_encoding(hid_t plist_id, H5T_cset_t* encoding);
NH5API herr_t H5Pset_nlinks(hid_t plist_id, size_t nlinks);
NH5API herr_t H5Pget_nlinks(hid_t plist_id, size_t* nlinks);
NH5API herr_t H5Pset_elink_prefix(hid_t plist_id, const char* prefix);
NH5API herr_t H5Pset_link_creation_order(hid_t plist_id, unsigned crt_order_flags);
NH5API herr_t H5Pget_link_creation_order(hid_t plist_id, unsigned* crt_order_flags);
NH5API herr_t H5Pset_attr_creation_order(hid_t plist_id, unsigned crt_order_flags);
NH5API herr_t H5Pget_attr_creation_order(hid_t plist_id, unsigned* crt_order_flags);
NH5API herr_t H5Pset_link_phase_change(hid_t plist_id, unsigned max_compact, unsigned min_dense);
NH5API herr_t H5Pget_link_phase_change(hid_t plist_id, unsigned* max_compact, unsigned* min_dense);
NH5API herr_t H5Pset_attr_phase_change(hid_t plist_id, unsigned max_compact, unsigned min_dense);
NH5API herr_t H5Pget_attr_phase_change(hid_t plist_id, unsigned* max_compact, unsigned* min_dense);
NH5API herr_t H5Pset_est_link_info(hid_t plist_id, unsigned est_num_entries, unsigned est_name_len);
NH5API herr_t H5Pset_local_heap_size_hint(hid_t plist_id, size_t size_hint);
NH5API herr_t H5Pset_obj_track_times(hid_t plist_id, hbool_t track_times);
NH5API herr_t H5Pget_obj_track_times(hid_t plist_id, hbool_t* track_times);
NH5API herr_t H5Pset_copy_object(hid_t plist_id, unsigned crt_intmd);
NH5API herr_t H5Pget_copy_object(hid_t plist_id, unsigned* crt_intmd);
NH5API herr_t H5Pset_layout(hid_t plist_id, H5D_layout_t layout);
typedef enum { H5D_VDS_ERROR = -1, H5D_VDS_FIRST_MISSING = 0, H5D_VDS_LAST_AVAILABLE = 1 } H5D_vds_view_t;
NH5API herr_t H5Pset_virtual(hid_t dcpl_id, hid_t vspace_id, const char* src_file_name, const char* src_dset_name, hid_t src_space_id);
NH5API herr_t H5Pget_virtual_count(hid_t dcpl_id, size_t* count);
NH5API hid_t H5Pget_virtual_vspace(hid_t dcpl_id, size_t index);
NH5API hid_t H5Pget_virtual_srcspace(hid_t dcpl_id, size_t index);
NH5API ssize_t H5Pget_virtual_filename(hid_t dcpl_id, size_t index, char* name, size_t size);
NH5API ssize_t H5Pget_virtual_dsetname(hid_t dcpl_id, size_t index, char* name, size_t size);
NH5API herr_t H5Pset_virtual_view(hid_t dapl_id, H5D_vds_view_t view);
NH5API herr_t H5Pget_virtual_view(hid_t dapl_id, H5D_vds_view_t* view);
NH5API herr_t H5Pset_virtual_printf_gap(hid_t dapl_id, hsize_t gap_size);
NH5API herr_t H5Pget_virtual_printf_gap(hid_t dapl_id, hsize_t* gap_size);
NH5API herr_t H5Pset_virtual_prefix(hid_t dapl_id, const char* prefix);
NH5API ssize_t H5Pget_virtual_prefix(hid_t dapl_id, char* prefix, size_t size);
NH5API H5D_layout_t H5Pget_layout(hid_t plist_id);
NH5API herr_t H5Pset_chunk(hid_t plist_id, int ndims, const hsize_t dim[]);
NH5API int H5Pget_chunk(hid_t plist_id, int max_ndims, hsize_t dim[]);
NH5API herr_t H5Pset_chunk_opts(hid_t plist_id, unsigned opts);
NH5API herr_t H5Pget_chunk_opts(hid_t plist_id, unsigned* opts);
NH5API herr_t H5Pset_deflate(hid_t plist_id, unsigned level);
NH5API herr_t H5Pset_shuffle(hid_t plist_id);
NH5API herr_t H5Pset_fletcher32(hid_t plist_id);
NH5API herr_t H5Pset_nbit(hid_t plist_id);
NH5API herr_t H5Pset_scaleoffset(hid_t plist_id, H5Z_SO_scale_type_t scale_type, int scale_factor);
NH5API herr_t H5Pset_szip(hid_t plist_id, unsigned options_mask, unsigned pixels_per_block);
NH5API herr_t H5Pset_filter(hid_t plist_id, H5Z_filter_t filter, unsigned int flags, size_t cd_nelmts, const unsigned int c_values[]);
NH5API int H5Pget_nfilters(hid_t plist_id);
NH5API H5Z_filter_t H5Pget_filter2(hid_t plist_id, unsigned filter, unsigned int* flags, size_t* cd_nelmts, unsigned cd_values[], size_t namelen, char name[], unsigned* filter_config);
NH5API H5Z_filter_t H5Pget_filter1(hid_t plist_id, unsigned filter, unsigned int* flags, size_t* cd_nelmts, unsigned cd_values[], size_t namelen, char name[]);
NH5API herr_t H5Pget_filter_by_id2(hid_t plist_id, H5Z_filter_t id, unsigned int* flags, size_t* cd_nelmts, unsigned cd_values[], size_t namelen, char name[], unsigned* filter_config);
NH5API herr_t H5Pmodify_filter(hid_t plist_id, H5Z_filter_t filter, unsigned int flags, size_t cd_nelmts, const unsigned int cd_values[]);
NH5API herr_t H5Premove_filter(hid_t plist_id, H5Z_filter_t filter);
NH5API htri_t H5Pall_filters_avail(hid_t plist_id);
NH5API herr_t H5Pset_fill_value(hid_t plist_id, hid_t type_id, const void* value);
NH5API herr_t H5Pget_fill_value(hid_t plist_id, hid_t type_id, void* value);
NH5API herr_t H5Pfill_value_defined(hid_t plist, H5D_fill_value_t* status);
NH5API herr_t H5Pset_alloc_time(hid_t plist_id, H5D_alloc_time_t alloc_time);
NH5API herr_t H5Pget_alloc_time(hid_t plist_id, H5D_alloc_time_t* alloc_time);
NH5API herr_t H5Pset_fill_time(hid_t plist_id, H5D_fill_time_t fill_time);
NH5API herr_t H5Pget_fill_time(hid_t plist_id, H5D_fill_time_t* fill_time);
NH5API herr_t H5Pset_external(hid_t plist_id, const char* name, off_t offset, hsize_t size);
NH5API int H5Pget_external_count(hid_t plist_id);

/* H5R */
NH5API herr_t H5Rcreate(void* ref, hid_t loc_id, const char* name, H5R_type_t ref_type, hid_t space_id);
NH5API hid_t H5Rdereference2(hid_t obj_id, hid_t oapl_id, H5R_type_t ref_type, const void* ref);
NH5API hid_t H5Rdereference1(hid_t obj_id, H5R_type_t ref_type, const void* ref);
NH5API hid_t H5Rget_region(hid_t dataset, H5R_type_t ref_type, const void* ref);
NH5API herr_t H5Rget_obj_type2(hid_t id, H5R_type_t ref_type, const void* ref, H5O_type_t* obj_type);
NH5API H5G_obj_t H5Rget_obj_type1(hid_t id, H5R_type_t ref_type, const void* ref);
NH5API ssize_t H5Rget_name(hid_t loc_id, H5R_type_t ref_type, const void* ref, char* name, size_t size);

/* H5Z */
NH5API htri_t H5Zfilter_avail(H5Z_filter_t id);
NH5API herr_t H5Zget_filter_info(H5Z_filter_t filter, unsigned int* filter_config_flags);
NH5API herr_t H5Zregister(const void* cls);
NH5API herr_t H5Zunregister(H5Z_filter_t id);

/* H5E */
NH5API herr_t H5Eset_auto2(hid_t estack_id, H5E_auto2_t func, void* client_data);
NH5API herr_t H5Eget_auto2(hid_t estack_id, H5E_auto2_t* func, void** client_data);
NH5API herr_t H5Eprint2(hid_t estack_id, FILE* stream);
NH5API herr_t H5Eclear2(hid_t estack_id);
NH5API herr_t H5Ewalk2(hid_t estack_id, H5E_direction_t direction, H5E_walk2_t func, void* client_data);
NH5API ssize_t H5Eget_msg(hid_t msg_id, H5E_type_t* type, char* msg, size_t size);
NH5API hid_t H5Eget_current_stack(void);
NH5API herr_t H5Eclose_stack(hid_t estack_id);
NH5API ssize_t H5Eget_num(hid_t error_stack_id);
NH5API const char* neoh5_H5Elast(void);

/* H5DS (dimension scales, from the high-level library) */
NH5API herr_t H5DSset_scale(hid_t dsid, const char* dimname);
NH5API htri_t H5DSis_scale(hid_t did);
NH5API herr_t H5DSattach_scale(hid_t did, hid_t dsid, unsigned int idx);
NH5API herr_t H5DSdetach_scale(hid_t did, hid_t dsid, unsigned int idx);
NH5API htri_t H5DSis_attached(hid_t did, hid_t dsid, unsigned int idx);
NH5API int H5DSget_num_scales(hid_t did, unsigned int dim);
NH5API herr_t H5DSset_label(hid_t did, unsigned int idx, const char* label);
NH5API ssize_t H5DSget_label(hid_t did, unsigned int idx, char* label, size_t size);
NH5API ssize_t H5DSget_scale_name(hid_t did, char* name, size_t size);
typedef herr_t (*H5DS_iterate_t)(hid_t dset, unsigned dim, hid_t scale, void* visitor_data);
NH5API herr_t H5DSiterate_scales(hid_t did, unsigned int dim, int* ds_idx, H5DS_iterate_t visitor, void* visitor_data);

/* versioned aliases (HDF5 1.10 defaults) */
#define H5Gcreate H5Gcreate2
#define H5Gopen H5Gopen2
#define H5Dcreate H5Dcreate2
#define H5Dopen H5Dopen2
#define H5Acreate H5Acreate2
#define H5Aiterate H5Aiterate2
#define H5Tcommit H5Tcommit2
#define H5Topen H5Topen2
#define H5Tarray_create H5Tarray_create2
#define H5Tget_array_dims H5Tget_array_dims2
#define H5Eset_auto H5Eset_auto2
#define H5Eget_auto H5Eget_auto2
#define H5Eprint H5Eprint2
#define H5Eclear H5Eclear2
#define H5Ewalk H5Ewalk2
#define H5Rdereference H5Rdereference2
#define H5Rget_obj_type H5Rget_obj_type2
#define H5Pget_filter H5Pget_filter2
#define H5Pget_filter_by_id H5Pget_filter_by_id2

#ifdef __cplusplus
}
#endif

#endif
