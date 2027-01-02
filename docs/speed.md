# Speed

`bench/bench_hdf5.c` uses only the HDF5 C API, so the same program runs with libhdf5 and with this
library, which writes an HDF5 (`.h5`) or a JData (`.pmat`) file. `make bench` runs all three.

Measured 2027-01-02 on an AMD Ryzen 7 9800X3D (8 cores, 16 threads) with Linux and files in memory
(`/dev/shm`), so that the libraries are compared and not a disk. libhdf5 is version 2.0.0, as h5py
ships it. Times are the best of 9 runs (libhdf5: 3) in milliseconds, sizes in MB. Every value read was
compared with the one written. Where no time to write is given, the case reads the file of the one above it.

| Case | libhdf5 write | `.h5` | `.pmat` | libhdf5 read | `.h5` | `.pmat` | libhdf5 size | `.h5` | `.pmat` |
|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| one array of doubles, 256 MB | 38.2 | 17.9 | 18.8 | 16.9 | 11.1 | 11.0 | 256.00 | 256.00 | 256.00 |
| the same: columns, and every third row | – | – | – | 1022 | 23.8 | 22.1 |  |  |  |
| the same: single values | – | – | – | 66.9 | 19.8 | 20.2 |  |  |  |
| in chunks of 1 MB | 39.9 | 15.8 | 16.1 | 22.4 | 12.0 | 13.9 | 256.02 | 256.01 | 256.01 |
| with checksums | 84.4 | 37.1 | 16.1 | 57.8 | 13.2 | 13.9 | 256.02 | 256.02 | 256.01 |
| deflate, level 4 | 2079 | 201 | 32.5 | 341 | 22.9 | 10.3 | 59.25 | 58.33 | 35.00 |
| shuffle and deflate | 1462 | 80.7 | 31.2 | 500 | 11.9 | 10.3 | 35.24 | 34.83 | 35.00 |
| the same: rows and columns | – | – | – | 10437 | 45.4 | 45.4 |  |  |  |
| integers, shuffle and deflate | 832 | 48.1 | 8.31 | 282 | 6.86 | 4.29 | 21.15 | 19.83 | 18.99 |
| 10,000 rows, appended one by one | 25.3 | 20.4 | 21.3 | 7.81 | 2.35 | 3.05 | 80.01 | 80.01 | 80.01 |
| the same, compressed | 475 | 47.0 | 27.7 | 157 | 3.43 | 2.75 | 11.18 | 11.06 | 10.78 |
| 10,000 datasets of 100 numbers | 50.4 | 23.4 | 26.5 | 55.2 | 14.2 | 16.6 | 11.28 | 10.18 | 8.14 |
| 10,000 single numbers | 45.4 | 19.3 | 21.0 | 53.1 | 12.6 | 14.3 | 3.25 | 2.18 | 0.17 |
| 4,680 groups, 4,096 datasets | 41.0 | 19.0 | 21.0 | 38.4 | 10.4 | 17.2 | 2.27 | 2.03 | 0.50 |
| 1,000 attributes | 2.25 | 1.41 | 1.79 | 0.91 | 0.50 | 0.54 | 0.07 | 0.06 | 0.02 |
| 200,000 strings | 10.7 | 4.81 | 7.08 | 17.3 | 5.85 | 2.71 | 10.67 | 10.72 | 4.42 |
| 2 million records | 5.64 | 2.75 | 2.87 | 2.48 | 1.94 | 1.97 | 48.00 | 48.00 | 48.00 |
| the same: one member | – | – | – | 8.43 | 0.89 | 0.87 |  |  |  |
| doubles stored as 16-bit integers | 24.7 | 4.85 | 4.97 | 14.3 | 7.48 | 7.46 | 64.00 | 64.00 | 64.00 |
| big-endian doubles | 64.4 | 15.4 | 18.4 | 41.0 | 12.3 | 11.0 | 256.00 | 256.00 | 256.00 |
| an empty file, 1,000 times | 23.2 | 6.91 | 6.53 | 19.9 | 6.72 | 6.82 | 0.0021 | 0.0004 | 0.0001 |

What the numbers say:

- **Arrays that are not compressed** are limited by copying memory. Several threads make that about
  twice as fast; with one thread the time is that of libhdf5. Their size is that of the numbers in every format.
- **Compressed datasets** gain most: chunks are compressed in parallel, by faster code. libhdf5 uses one
  thread. With one thread, deflate is written 1.1 to 1.8 times as fast, and a `.pmat` file 5 to 15 times.
- **A `.pmat` file** uses Zstandard after a byte shuffle where the program asks for deflate. That is
  0.7 to 4% smaller here than shuffle and deflate on doubles and 10% on integers, and 41% smaller than deflate alone.
- **Small objects** take much less room in a `.pmat` file: a number needs its name and its bytes, an HDF5
  dataset a header of 200 bytes and more.
- **Parts of datasets** (columns, rows of compressed chunks) are fast because decoded chunks stay in memory. A
  program can give libhdf5 a larger chunk cache too, which helps it in the case "rows and columns".
