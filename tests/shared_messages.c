/* writes a file with shared object header messages through libhdf5. usage: shared_messages file.h5 */
#include <stdio.h>
#include <hdf5.h>

typedef struct {
    int count;
    double level;
} item_t;

int main(int argc, char** argv) {
    hsize_t dims[2] = {6, 5}, chunk[2] = {3, 5};
    item_t x[30];
    char name[16];
    int i, k;
    hid_t fcpl = H5Pcreate(H5P_FILE_CREATE), fapl = H5Pcreate(H5P_FILE_ACCESS), dcpl = H5Pcreate(H5P_DATASET_CREATE);
    hid_t s = H5Screate_simple(2, dims, NULL), t = H5Tcreate(H5T_COMPOUND, sizeof(item_t)), f, d, a;
    if (argc < 2) {
        return 1;
    }
    H5Pset_shared_mesg_nindexes(fcpl, 3);
    H5Pset_shared_mesg_index(fcpl, 0, H5O_SHMESG_SDSPACE_FLAG | H5O_SHMESG_DTYPE_FLAG, 10);
    H5Pset_shared_mesg_index(fcpl, 1, H5O_SHMESG_FILL_FLAG | H5O_SHMESG_PLINE_FLAG, 10);
    H5Pset_shared_mesg_index(fcpl, 2, H5O_SHMESG_ATTR_FLAG, 20);
    H5Pset_libver_bounds(fapl, H5F_LIBVER_LATEST, H5F_LIBVER_LATEST);
    f = H5Fcreate(argv[1], H5F_ACC_TRUNC, fcpl, fapl);
    H5Tinsert(t, "count", HOFFSET(item_t, count), H5T_NATIVE_INT);
    H5Tinsert(t, "level", HOFFSET(item_t, level), H5T_NATIVE_DOUBLE);
    for (i = 0; i < 30; i++) {
        x[i].count = i;
        x[i].level = i * 0.5;
    }
    H5Pset_chunk(dcpl, 2, chunk);
    H5Pset_shuffle(dcpl);
    H5Pset_deflate(dcpl, 5);
    H5Pset_fill_value(dcpl, t, &x[7]);
    for (k = 0; k < 4; k++) {
        snprintf(name, sizeof(name), "d%d", k);
        d = H5Dcreate2(f, name, t, s, H5P_DEFAULT, dcpl, H5P_DEFAULT);
        if (k < 3) {
            H5Dwrite(d, t, H5S_ALL, H5S_ALL, H5P_DEFAULT, x);
        }
        for (i = 0; i < (k == 2 ? 12 : 2); i++) {        /* twelve: in dense storage */
            snprintf(name, sizeof(name), "at%d", i);
            a = H5Acreate2(d, name, t, s, H5P_DEFAULT, H5P_DEFAULT);
            H5Awrite(a, t, x);
            H5Aclose(a);
        }
        H5Dclose(d);
    }
    return H5Fclose(f) < 0;
}
