/*
 * H5Tconvert: numbers of every kind into each other, then text, records, lists, enumerations,
 * arrays and bit fields. See h5api.h.
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "h5api.h"
#include <math.h>

#define D H5P_DEFAULT
#define NV 18
/* for the small floats, no numbers beyond their range: libhdf5 1.10 gives some of those other
 * values than infinity, or one that is rounded up from below the normal range */
static const double values[2][NV] = {
    {0, 1, -1, 2.5, -2.5, 3.5, 100.7, 127.5, -128.5, 300, 70000, -70000, 1e10, -1e10, 0.1, 65519.9, 65520, 4.2e-7},
    {0, 1, -1, 2.5, -2.5, 3.5, 100.7, 127.5, -128.5, 300, 65500, -65500, 1e-4, -20000, 0.1, 30000, 32000, 4.2e-7}
};

typedef struct {
    const char* name;
    hid_t t;
    int small;                                  /* a float of less than 32 bits */
} num;
static num nums[40];
static int nnum = 0;

static void add(const char* name, hid_t t) {
    nums[nnum].name = name;
    nums[nnum].small = H5Tget_class(t) == H5T_FLOAT && H5Tget_size(t) < 4;
    nums[nnum++].t = t;
}

/* an integer that uses only some of its bits */
static hid_t some(hid_t base, size_t prec, size_t off) {
    hid_t t = H5Tcopy(base);
    OK(H5Tset_precision(t, prec));
    OK(H5Tset_offset(t, off));
    return t;
}
/* a float with fields of its own */
static hid_t fl(hid_t base, size_t size, size_t prec, size_t e, size_t m, size_t bias) {
    hid_t t = H5Tcopy(base);
    if (size > H5Tget_size(t)) {
        OK(H5Tset_size(t, size));
        OK(H5Tset_precision(t, prec));
    }
    OK(H5Tset_fields(t, prec - 1, m, e, 0, m));
    OK(H5Tset_precision(t, prec));
    OK(H5Tset_size(t, size));
    OK(H5Tset_ebias(t, bias));
    return t;
}

static void hex(const void* p, size_t n, size_t count) {
    const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < count; i++) {
        printf(" ");
        for (size_t k = 0; k < n; k++) {
            printf("%02x", b[i * n + k]);
        }
    }
    printf("\n");
}

static void numbers(void) {
    static unsigned char src[2][40][NV * 16];
    unsigned char buf[(NV + 4) * 16];
    add("i8", H5T_STD_I8LE);
    add("u8", H5T_STD_U8LE);
    add("i16", H5T_STD_I16LE);
    add("u16", H5T_STD_U16LE);
    add("i32", H5T_STD_I32LE);
    add("u32", H5T_STD_U32LE);
    add("i64", H5T_STD_I64LE);
    add("u64", H5T_STD_U64LE);
    add("i16be", H5T_STD_I16BE);
    add("u32be", H5T_STD_U32BE);
    add("i64be", H5T_STD_I64BE);
    add("f32", H5T_IEEE_F32LE);
    add("f64", H5T_IEEE_F64LE);
    add("f32be", H5T_IEEE_F32BE);
    add("f64be", H5T_IEEE_F64BE);
    add("half", fl(H5T_IEEE_F32LE, 2, 16, 5, 10, 15));
    add("halfbe", fl(H5T_IEEE_F32BE, 2, 16, 5, 10, 15));
    add("bf16", fl(H5T_IEEE_F32LE, 2, 16, 8, 7, 127));
    add("f24", fl(H5T_IEEE_F32LE, 3, 24, 7, 16, 63));
    add("f128", fl(H5T_IEEE_F64LE, 16, 128, 15, 112, 16383));
    add("i12of16", some(H5T_STD_I16LE, 12, 2));
    add("u12of16be", some(H5T_STD_U16BE, 12, 0));
    add("i40of64", some(H5T_STD_I64LE, 40, 8));
    add("u5of8", some(H5T_STD_U8LE, 5, 3));
    for (int i = 0; i < nnum; i++) {
        for (int set = nums[i].small; set < 2; set++) {
            memset(buf, 0, sizeof(buf));
            memcpy(buf, values[set], sizeof(values[set]));
            OK(H5Tconvert(H5T_NATIVE_DOUBLE, nums[i].t, NV, buf, NULL, D));
            memcpy(src[set][i], buf, NV * 16);
            printf("%s:", nums[i].name);
            hex(buf, H5Tget_size(nums[i].t), NV);
        }
    }
    for (int i = 0; i < nnum; i++) {
        for (int k = 0; k < nnum; k++) {
            const hid_t a = nums[i].t, b = nums[k].t;
            const int set = nums[i].small || nums[k].small;
            /* libhdf5 1.10 only swaps the bytes of these, whatever the sign or precision */
            if (H5Tget_class(a) == H5T_INTEGER && H5Tget_class(b) == H5T_INTEGER && H5Tget_size(a) == H5Tget_size(b)
                    && H5Tget_order(a) != H5Tget_order(b)
                    && (H5Tget_sign(a) != H5Tget_sign(b) || H5Tget_precision(a) != H5Tget_precision(b))) {
                continue;
            }
            if (nums[i].small && H5Tget_class(b) == H5T_INTEGER && H5Tget_size(b) == 8 && H5Tget_sign(b) == H5T_SGN_2) {
                continue;                       /* 1.10 gives other numbers than -1 for -1 */
            }
            memset(buf, 0, sizeof(buf));
            memcpy(buf, src[set][i], NV * 16);
            OK(H5Tconvert(a, b, NV, buf, NULL, D));
            printf("%s > %s:", nums[i].name, nums[k].name);
            hex(buf, H5Tget_size(b), NV);
        }
    }
    {                                           /* infinite and not a number, between floats */
        for (int i = 0; i < nnum; i++) {
            if (H5Tget_class(nums[i].t) != H5T_FLOAT) {
                continue;
            }
            const double odd[5] = {HUGE_VAL, -HUGE_VAL, NAN, 1e300, -1e-300};
            double back[10] = {0};
            unsigned char b[16 * 5];
            memset(b, 0, sizeof(b));
            memcpy(b, odd, sizeof(odd));
            OK(H5Tconvert(H5T_NATIVE_DOUBLE, nums[i].t, 5, b, NULL, D));
            memcpy(back, b, sizeof(b));
            OK(H5Tconvert(nums[i].t, H5T_NATIVE_DOUBLE, 5, back, NULL, D));
            printf("%s: %d %d %d %d %d\n", nums[i].name, isinf(back[0]) && back[0] > 0, isinf(back[1]) && back[1] < 0,
                   isnan(back[2]) != 0, isinf(back[3]) || back[3] > 1e299, back[4] == 0 || back[4] > -1e-299);
        }
    }
}

static void text(void) {
    const char* const in[4] = {"", "ab", "abcdef", "a b  "};
    for (int from = 0; from < 3; from++) {
        for (int to = 0; to < 3; to++) {
            for (int len = 3; len <= 8; len += 5) {
                char buf[4 * 8];
                hid_t a = H5Tcopy(H5T_C_S1), b = H5Tcopy(H5T_C_S1);
                OK(H5Tset_size(a, 6));
                OK(H5Tset_strpad(a, (H5T_str_t)from));
                OK(H5Tset_size(b, len));
                OK(H5Tset_strpad(b, (H5T_str_t)to));
                memset(buf, 0, sizeof(buf));
                for (int i = 0; i < 4; i++) {
                    memset(buf + 6 * i, from == 2 ? ' ' : 0, 6);
                    memcpy(buf + 6 * i, in[i], strlen(in[i]));
                }
                OK(H5Tconvert(a, b, 4, buf, NULL, D));
                printf("text %d > %d of %d:", from, to, len);
                hex(buf, len, 4);
                H5Tclose(a);
                H5Tclose(b);
            }
        }
    }
}

static void records(void) {
    typedef struct {
        int a;
        double b;
        short c[3];
        hvl_t l;
        char* s;
    } big;
    typedef struct {
        hvl_t l;
        float b;
        int c[3];
        long long extra;
        char* s;
    } other;
    const hsize_t three = 3;
    hid_t t = H5Tcreate(H5T_COMPOUND, sizeof(big)), u = H5Tcreate(H5T_COMPOUND, sizeof(other)), v, w, str, a3, b3;
    union {
        big a[2];
        other b[2];
    } x;
    other bk[2];
    short nums2[3] = {7, 8, -9};
    char words[2][6] = {"first", "last"};

    str = H5Tcopy(H5T_C_S1);
    OK(H5Tset_size(str, H5T_VARIABLE));
    a3 = H5Tarray_create2(H5T_NATIVE_SHORT, 1, &three);
    b3 = H5Tarray_create2(H5T_NATIVE_INT, 1, &three);
    v = H5Tvlen_create(H5T_NATIVE_SHORT);
    w = H5Tvlen_create(H5T_NATIVE_DOUBLE);
    OK(H5Tinsert(t, "a", HOFFSET(big, a), H5T_NATIVE_INT));
    OK(H5Tinsert(t, "b", HOFFSET(big, b), H5T_NATIVE_DOUBLE));
    OK(H5Tinsert(t, "c", HOFFSET(big, c), a3));
    OK(H5Tinsert(t, "l", HOFFSET(big, l), v));
    OK(H5Tinsert(t, "s", HOFFSET(big, s), str));
    OK(H5Tinsert(u, "l", HOFFSET(other, l), w));
    OK(H5Tinsert(u, "b", HOFFSET(other, b), H5T_NATIVE_FLOAT));
    OK(H5Tinsert(u, "c", HOFFSET(other, c), b3));
    OK(H5Tinsert(u, "extra", HOFFSET(other, extra), H5T_NATIVE_LLONG));
    OK(H5Tinsert(u, "s", HOFFSET(other, s), str));
    memset(&x, 0, sizeof(x));
    memset(bk, 0, sizeof(bk));
    for (int i = 0; i < 2; i++) {
        x.a[i].a = i + 1;
        x.a[i].b = i + 0.25;
        x.a[i].c[2] = (short)(-5 * i);
        x.a[i].l.len = i ? 3 : 0;
        x.a[i].l.p = i ? nums2 : NULL;
        x.a[i].s = words[i];
        bk[i].extra = 99;
    }
    OK(H5Tconvert(t, u, 2, &x, bk, D));
    for (int i = 0; i < 2; i++) {
        const double* q = (const double*)x.b[i].l.p;
        printf("record %d: %g %d %d [%g %g %g] %s\n", i, x.b[i].b, x.b[i].c[2], (int)x.b[i].l.len, i ? q[0] : 0, i ? q[1] : 0,
               i ? q[2] : 0, x.b[i].s);
    }
    P(x.b[1].extra);
    F(H5Tconvert(t, H5T_NATIVE_INT, 1, &x, NULL, D));
    F(H5Tconvert(H5T_NATIVE_INT, str, 1, &x, NULL, D));
    F(H5Tconvert(a3, H5T_NATIVE_INT, 1, &x, NULL, D));
    {
        const hsize_t two = 2;
        hid_t c2 = H5Tarray_create2(H5T_NATIVE_INT, 1, &two);
        F(H5Tconvert(a3, c2, 1, &x, NULL, D));
        OK(H5Tclose(c2));
    }
    OK(H5Tclose(t));
    OK(H5Tclose(u));
    OK(H5Tclose(v));
    OK(H5Tclose(w));
    OK(H5Tclose(a3));
    OK(H5Tclose(b3));
    OK(H5Tclose(str));
}

static void others(void) {
    /* enumerations by name; a value without a name in the other one has all bits set */
    int e1[4] = {0, 1, 2, 7};
    short two = 2, three = 3;
    int zero = 0, one = 1, val = 2;
    unsigned char o[4] = {1, 2, 3, 4};
    unsigned char bits[8] = {0x12, 0x34, 0xff, 0x80, 1, 2, 3, 4};
    hid_t a = H5Tenum_create(H5T_NATIVE_INT), b = H5Tenum_create(H5T_NATIVE_SHORT), t, u;
    OK(H5Tenum_insert(a, "zero", &zero));
    OK(H5Tenum_insert(a, "one", &one));
    OK(H5Tenum_insert(a, "two", &val));
    OK(H5Tenum_insert(b, "one", &three));
    OK(H5Tenum_insert(b, "zero", &two));
    val = 5;
    OK(H5Tenum_insert(b, "two", &val));
    OK(H5Tconvert(a, b, 4, e1, NULL, D));
    printf("enum:");
    hex(e1, 2, 4);
    OK(H5Tconvert(b, a, 3, e1, NULL, D));
    printf("enum:");
    hex(e1, 4, 3);
    OK(H5Tclose(a));
    OK(H5Tclose(b));

    t = H5Tcreate(H5T_OPAQUE, 4);
    OK(H5Tset_tag(t, "one"));
    OK(H5Tconvert(t, t, 1, o, NULL, D));
    hex(o, 1, 4);
    OK(H5Tclose(t));

    OK(H5Tconvert(H5T_STD_B16LE, H5T_STD_B16BE, 4, bits, NULL, D));
    printf("bits:");
    hex(bits, 2, 4);
    OK(H5Tconvert(H5T_STD_B16BE, H5T_STD_B8LE, 4, bits, NULL, D));
    printf("bits:");
    hex(bits, 1, 4);
    OK(H5Tconvert(H5T_STD_B8LE, H5T_STD_B32LE, 2, bits, NULL, D));
    printf("bits:");
    hex(bits, 4, 2);
    u = H5Tcopy(H5T_STD_B16LE);
    OK(H5Tset_precision(u, 7));
    OK(H5Tset_offset(u, 3));
    OK(H5Tconvert(H5T_STD_B32LE, u, 2, bits, NULL, D));
    printf("bits:");
    hex(bits, 2, 2);
    OK(H5Tclose(u));
    F(H5Tconvert(H5T_STD_REF_OBJ, H5T_STD_I64LE, 1, bits, NULL, D));
    OK(H5Tconvert(H5T_STD_REF_OBJ, H5T_STD_REF_OBJ, 1, bits, NULL, D));
}

int main(void) {
    quiet();
    numbers();
    text();
    records();
    others();
    return 0;
}
