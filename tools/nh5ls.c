/* nh5ls - list the contents of an HDF5 file with NeoH5 (like h5ls -r) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "neoh5.h"

static const char* cls[] = {"int", "float", "time", "string", "bits", "opaque", "record", "ref", "enum", "list", "array",
                            "complex"
                           };

static void attrs(nh5_t n, const char* ind) {
    int64_t na = nh5_nattrs(n);
    for (int64_t i = 0; i < na; i++) {
        char name[256];
        nh5_attr_name(n, i, name, sizeof(name));
        nh5_t a = nh5_attr(n, name);
        nh5_t t = nh5_type_of(a);
        nh5_typeinfo ti;
        nh5_type_info(t, &ti);
        uint64_t d[32];
        int r = nh5_shape(a, d, NULL);
        printf("%s@%s  %s%zu rank=%d\n", ind, name, cls[ti.cls], ti.size, r);
        nh5_close(t);
        nh5_close(a);
    }
}

static void list(nh5_t g, const char* path, int depth) {
    int64_t n = nh5_nchildren(g);
    char ind[64];
    memset(ind, ' ', sizeof(ind));
    ind[depth * 2 < 62 ? depth * 2 + 2 : 62] = 0;
    for (int64_t i = 0; i < n; i++) {
        char name[1024], full[4096];
        int kind;
        nh5_child(g, i, name, sizeof(name), &kind);
        snprintf(full, sizeof(full), "%s/%s", strcmp(path, "/") ? path : "", name);
        if (kind == -2 || kind == -3) {
            printf("%s%s  (%s link)\n", ind, full, kind == -2 ? "soft" : "external");
            continue;
        }
        nh5_t c = nh5_get(g, name);
        if (c < 0) {
            printf("%s%s  ERROR %s\n", ind, full, nh5_errmsg());
            continue;
        }
        if (kind == NH5_GROUP) {
            printf("%s%s/\n", ind, full);
            attrs(c, ind);
            if (depth < 30) {
                list(c, full, depth + 1);
            }
        } else if (kind == NH5_DATASET) {
            uint64_t d[32], ch[32];
            int r = nh5_shape(c, d, NULL);
            nh5_t t = nh5_type_of(c);
            nh5_typeinfo ti;
            nh5_type_info(t, &ti);
            int lay = nh5_layout(c, ch);
            printf("%s%s  %s%zu {", ind, full, cls[ti.cls], ti.size);
            for (int k = 0; k < r; k++) {
                printf("%s%llu", k ? "," : "", (unsigned long long)d[k]);
            }
            printf("} %s\n", lay == 2 ? "chunked" : (lay == 0 ? "compact" : "contiguous"));
            attrs(c, ind);
            nh5_close(t);
        } else {
            printf("%s%s  (type)\n", ind, full);
        }
        nh5_close(c);
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: nh5ls file.h5\n");
        return 1;
    }
    nh5_t f = nh5_open(argv[1], "r");
    if (f < 0) {
        fprintf(stderr, "%s\n", nh5_errmsg());
        return 1;
    }
    printf("/\n");
    attrs(f, "  ");
    list(f, "/", 0);
    nh5_close(f);
    return 0;
}
