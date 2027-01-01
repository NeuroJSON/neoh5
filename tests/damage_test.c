/*
 * Damaged files: every byte of the metadata of the given files is changed, and the checksum of
 * its block corrected so that the change gets past it. Whatever comes of it, the library must
 * return (with an error or some values) and not crash, hang or ask for absurd amounts of memory.
 * usage: damage_test changes-per-file file...   (writes damaged.h5 into the current directory)
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "neoh5.h"

static int opened, objects, errors;

/* ------------------------------------------------ Jenkins' lookup3 hash, as HDF5 uses it */
static uint32_t rot(uint32_t x, int k) {
    return (x << k) | (x >> (32 - k));
}
static uint32_t lookup3(const unsigned char* p, size_t n) {
    uint32_t a, b, c, w[3];
    a = b = c = 0xdeadbeefu + (uint32_t)n;
    while (n > 0) {
        const size_t k = n > 12 ? 12 : n;
        unsigned char t[12] = {0};
        memcpy(t, p, k);
        for (int i = 0; i < 3; i++) {
            w[i] = t[4 * i] | ((uint32_t)t[4 * i + 1] << 8) | ((uint32_t)t[4 * i + 2] << 16) | ((uint32_t)t[4 * i + 3] << 24);
        }
        a += w[0];
        b += w[1];
        c += w[2];
        p += k;
        n -= k;
        if (n > 0) {
            a = (a - c) ^ rot(c, 4);
            c += b;
            b = (b - a) ^ rot(a, 6);
            a += c;
            c = (c - b) ^ rot(b, 8);
            b += a;
            a = (a - c) ^ rot(c, 16);
            c += b;
            b = (b - a) ^ rot(a, 19);
            a += c;
            c = (c - b) ^ rot(b, 4);
            b += a;
        } else {
            c = (c ^ b) - rot(b, 14);
            a = (a ^ c) - rot(c, 11);
            b = (b ^ a) - rot(a, 25);
            c = (c ^ b) - rot(b, 16);
            a = (a ^ c) - rot(c, 4);
            b = (b ^ a) - rot(a, 14);
            c = (c ^ b) - rot(b, 24);
        }
    }
    return c;
}

/* ------------------------------------------------ everything in a file is read */
static void values(nh5_t h) {
    uint64_t d[32], n = 1;
    nh5_typeinfo ti;
    const int r = nh5_shape(h, d, NULL);
    const nh5_t t = nh5_type_of(h);

    objects++;
    if (r < -2 || r == -1 || t < 0 || nh5_type_info(t, &ti) < 0) {
        errors++;
        nh5_close(t);
        return;
    }
    for (int i = 0; i < r; i++) {
        n = d[i] && n > 1000000 / d[i] ? 1000001 : n * d[i];
    }
    if (r != -2 && n <= 1000000 && ti.size <= 4000000 / (n ? n : 1)) {
        void* buf = calloc(n ? n : 1, ti.size ? ti.size : 1);
        if (nh5_read(h, t, NULL, NULL, NULL, buf) < 0) {
            errors++;
        }
        nh5_reclaim(t, buf, n);                 /* also what was read before an error */
        free(buf);
    }
    nh5_close(t);
}

static void visit(nh5_t g, int depth) {
    char name[256];
    int kind;
    int64_t n = nh5_nattrs(g);

    for (int64_t i = 0; i < n && i < 100; i++) {
        if (nh5_attr_name(g, i, name, sizeof(name)) >= 0) {
            const nh5_t a = nh5_attr(g, name);
            if (a >= 0) {
                values(a);
            }
            nh5_close(a);
        }
    }
    if (nh5_kind(g) == NH5_DATASET) {
        nh5_layout(g, NULL);
        nh5_storage_size(g);
        values(g);
        return;
    }
    if (nh5_kind(g) == NH5_TYPE) {
        return;
    }
    n = nh5_nchildren(g);
    errors += n < 0;
    for (int64_t i = 0; i < n && i < 100 && depth < 4; i++) {
        if (nh5_child(g, i, name, sizeof(name), &kind) < 0) {
            continue;
        }
        const nh5_t c = nh5_get(g, name);
        errors += c < 0;
        if (c >= 0) {
            visit(c, depth + 1);
            nh5_close(c);
        }
    }
}

static void try(const unsigned char* b, size_t n) {
    FILE* f = fopen("damaged.h5", "wb");
    if (!f || fwrite(b, 1, n, f) != n || fclose(f)) {
        printf("cannot write damaged.h5\n");
        exit(2);
    }
    const nh5_t h = nh5_open("damaged.h5", "r");
    if (h >= 0) {
        opened++;
        visit(h, 0);
        nh5_close(h);
    }
}

int main(int argc, char** argv) {
    const size_t most = argc > 1 ? (size_t)atol(argv[1]) : 1000;
    static const char* const sig[] = {"\211HDF", "OHDR", "OCHK", "BTHD", "BTIN", "BTLF", "FRHP", "FHIB", "FHDB", "FAHD",
                                      "FADB", "EAHD", "EAIB", "EASB", "EADB", "SMTB", "TREE", "SNOD", "HEAP", "GCOL"
                                     };
    int slow = 0;
    for (int k = 2; k < argc; k++) {
        FILE* f = fopen(argv[k], "rb");
        if (!f) {
            return 2;
        }
        fseek(f, 0, SEEK_END);
        const size_t n = (size_t)ftell(f);
        unsigned char* b = (unsigned char*)malloc(n + 8);
        size_t* sum = (size_t*)calloc(n, sizeof(size_t)), *from = (size_t*)calloc(n, sizeof(size_t));
        unsigned char* meta = (unsigned char*)calloc(n, 1);
        size_t todo = 0, seen = 0;
        rewind(f);
        if (fread(b, 1, n, f) != n) {
            return 2;
        }
        fclose(f);
        opened = objects = errors = 0;
        try(b, n);
        if (opened != 1 || objects == 0) {
            printf("%s: cannot be read as it is: %s\n", argv[k], nh5_errmsg());
            return 1;
        }
        /* the blocks: with a checksum (found by trying all lengths), or the bytes that follow */
        for (size_t i = 0; i + 8 < n; i++) {
            int is = i == 0;
            for (size_t s = 0; s < sizeof(sig) / sizeof(sig[0]); s++) {
                is |= !memcmp(b + i, sig[s], 4);
            }
            if (!is) {
                continue;
            }
            size_t len = 0;
            for (size_t l = 8; l < 3000 && i + l + 4 <= n && !len; l++) {
                uint32_t v = b[i + l] | ((uint32_t)b[i + l + 1] << 8) | ((uint32_t)b[i + l + 2] << 16) | ((uint32_t)b[i + l + 3] << 24);
                if (v && v == lookup3(b + i, l)) {
                    len = l;
                }
            }
            for (size_t j = 0; j < (len ? len : 600) && i + j < n; j++) {
                meta[i + j] = 1;
                sum[i + j] = len ? i + len : 0;
                from[i + j] = i;
            }
        }
        for (size_t i = 0; i < n; i++) {
            todo += meta[i];
        }
        /* three changes of each byte, or of evenly spaced ones if that is too many */
        const size_t step = 3 * todo / most + 1;
        for (size_t i = 0; i < n; i++) {
            if (!meta[i]) {
                continue;
            }
            for (int c = 0; c < 3; c++) {
                if (seen++ % step) {
                    continue;
                }
                unsigned char old[5];
                const size_t at = sum[i];
                old[4] = b[i];
                b[i] = (unsigned char)(c == 0 ? b[i] + 1 : c == 1 ? (b[i] == 255 ? 0 : 255) : b[i] ^ 0x10);
                if (at) {
                    const uint32_t v = lookup3(b + from[i], at - from[i]);
                    memcpy(old, b + at, 4);
                    for (int q = 0; q < 4; q++) {
                        b[at + q] = (unsigned char)(v >> (8 * q));
                    }
                }
                const time_t t0 = time(NULL);
                try(b, n);
                if (time(NULL) - t0 > 5) {
                    printf("%s: byte %zu, change %d takes %d s\n", argv[k], i, c, (int)(time(NULL) - t0));
                    slow++;
                }
                if (at) {
                    memcpy(b + at, old, 4);
                }
                b[i] = old[4];
            }
        }
        printf("%s: %zu changes, %d files opened, %d objects read, %d errors\n", argv[k], (seen + step - 1) / step, opened, objects, errors);
        free(b);
        free(sum);
        free(from);
        free(meta);
    }
    remove("damaged.h5");
    return slow != 0;
}
