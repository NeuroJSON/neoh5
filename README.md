![NeoH5](https://neurojson.org/wiki/upload/neurojson_banner_long.png)

# NeoH5: a fast, compact library for HDF5 files and JData .pmat files in C++, C, Python and JavaScript

- **Copyright:** (C) 2026 Qianqian Fang \<q.fang at neu.edu\>
- **License:** BSD 3-Clause License or GNU General Public License version 3 or later, at your
  choice; see [LICENSE-BSD.txt](LICENSE-BSD.txt) and [LICENSE-GPL.txt](LICENSE-GPL.txt)
- **Version:** 0.2.0 (in development)
- **Github:** https://github.com/NeuroJSON/neoh5

[![CI](https://github.com/NeuroJSON/neoh5/actions/workflows/ci.yml/badge.svg)](https://github.com/NeuroJSON/neoh5/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/license-BSD--3--Clause%20OR%20GPL--3.0--or--later-blue.svg)](LICENSE-BSD.txt)
[![C++11](https://img.shields.io/badge/C%2B%2B-11%20or%20later-blue.svg)](#compile-neoh5)

## Table of Contents

- [Introduction](#introduction)
- [Installation](#installation)
- [Using NeoH5 in Python](#using-neoh5-in-python)
- [Using NeoH5 in C and C++](#using-neoh5-in-c-and-c)
- [Using NeoH5 in JavaScript (WebAssembly)](#using-neoh5-in-javascript-webassembly)
- [Moving a program from libhdf5](#moving-a-program-from-libhdf5)
- [Working with .pmat files](#working-with-pmat-files)
- [The nh5ls command line tool](#the-nh5ls-command-line-tool)
- [Supported features](#supported-features)
- [Performance](#performance)
- [Compile NeoH5](#compile-neoh5)
- [Contribution and Feedback](#contribution-and-feedback)
- [License and Acknowledgement](#license-and-acknowledgement)

## Introduction

NeoH5 reads and writes [HDF5](https://www.hdfgroup.org/solutions/hdf5/) files without the HDF5
library. It is an independent implementation of the file format: one small library with no
dependencies, which you can build in seconds and link into your program.

- **Fast.** Compressed arrays are written and read 10 to 40 times faster than with libhdf5 on a
  16-thread computer, and uncompressed ones up to twice as fast. See [Performance](#performance).
- **Compatible.** The files it writes open in other HDF5 software, and it reads files of every
  HDF5 version, up to 2.0.
- **Easy to adopt.** Programs written for the HDF5 C API can often be compiled with NeoH5 after changing
  one `#include`. Python users get `File`, `Group` and `Dataset` objects in the style of h5py.
- **Two formats, one interface.** The same calls read and write `.pmat` files, a binary JSON format
  that follows the [JData specification](https://neurojson.org/jdata/draft3). These are often smaller
  than HDF5 files.

Choose the interface that suits you:

| interface | for |
|---|---|
| [Python module](#using-neoh5-in-python) | numpy arrays in and out |
| [Native C API](#using-neoh5-in-c-and-c), `neoh5.h` | new C and C++ programs, and bindings for other languages |
| [JavaScript](#using-neoh5-in-javascript-webassembly) | web pages and Node.js |
| [HDF5-compatible C API](#moving-a-program-from-libhdf5), `neoh5_hdf5.h` | programs that already use `hdf5.h` |

## Installation

You need a C++11 compiler (GCC, Clang, Apple Clang or MinGW-w64) and GNU make:

```shell
git clone https://github.com/NeuroJSON/neoh5.git
cd neoh5
make -j4
```

This builds

- `lib/libneoh5.a` and `lib/libneoh5.so` (`libneoh5.dylib` on macOS, `neoh5.dll` on Windows), the library;
- `bin/nh5ls`, a tool that lists what is in a file.

The Python module needs only numpy. It finds the library in the source tree, so adding the module to
Python's path is enough:

```shell
export PYTHONPATH=$PWD/bindings/python
python3 -c "import neoh5"
```

To keep the library somewhere else, put it next to the module's `__init__.py`, or set `NEOH5_LIB` to
its full path.

## Using NeoH5 in Python

Write a file and read it back:

```python
import numpy as np
import neoh5

image = np.random.rand(200, 300, 100)

with neoh5.File("scan.h5", "w") as f:
    f["subject/age"] = 41                                  # groups are created as needed
    d = f.create_dataset("subject/image", data=image,
                         chunks=(50, 50, 50), compression="gzip", shuffle=True)
    d.attrs["unit"] = "mm"

with neoh5.File("scan.h5") as f:
    print(f["subject"].keys())                             # ['age', 'image']
    d = f["subject/image"]
    print(d.shape, d.attrs["unit"].decode())               # (200, 300, 100) mm
    part = d[10:20, :, 5]                                  # only the chunks it needs are read
    everything = d[...]
```

Text comes back as `bytes`, so use `.decode()` to get a `str`. The modes are `"r"` (read, the default), `"r+"` (read and change), `"w"` (create or replace) and
`"x"` (create, but never replace).

Change a file, and add rows to a dataset:

```python
with neoh5.File("log.h5", "w") as f:
    f.create_dataset("samples", shape=(0, 8), dtype="f4", maxshape=(None, 8), chunks=(1024, 8))

with neoh5.File("log.h5", "r+") as f:
    d = f["samples"]
    n = len(d)
    d.resize((n + 100, 8))
    d[n:] = np.ones((100, 8), "f4")
    f["notes"] = "first session"
    del f["notes"]
```

Show several files as one dataset, without copying their data:

```python
for i in range(3):
    with neoh5.File("part%d.h5" % i, "w") as f:
        f["x"] = np.arange(50.0) + 100 * i

with neoh5.File("all.h5", "w") as f:
    f.create_virtual("x", (3, 50), "f8",
                     [((i,), "part%d.h5" % i, "x", (50,), None) for i in range(3)])
```

Each source gives its place in the new dataset, the file, the dataset in it, that dataset's shape, and the
part to use (`None` for all).

These are the options of `create_dataset`:

| option | meaning |
|---|---|
| `data`, `shape`, `dtype` | the values, or the shape and type of a dataset to fill later |
| `chunks` | the shape of a chunk, such as `(100, 100)` |
| `maxshape` | how far it may grow; `None` for a dimension without limit |
| `compression` | `"gzip"`, a deflate level from 0 to 9, or `"lzf"` |
| `shuffle` | `True` groups the bytes of the numbers first, which usually makes files smaller |
| `fletcher32` | `True` adds checksums, which find damaged data |
| `scaleoffset`, `nbit` | store numbers in fewer bits |
| `fillvalue` | what elements that were never written read as |
| `native_complex` | `True` stores complex numbers in the type of HDF5 2.0. By default they are records with the members `r` and `i`, which every version reads |

## Using NeoH5 in C and C++

`neoh5.h` is a small C API. Every object is a handle of the type `nh5_t`, `nh5_close` closes any of
them, and a negative result is an error that `nh5_errmsg()` explains.

```c
/* example.c */
#include <stdio.h>
#include "neoh5.h"

int main(void) {
    double x[4][3] = {{1, 2, 3}, {4, 5, 6}, {7, 8, 9}, {10, 11, 12}}, row[3];
    uint64_t dims[2] = {4, 3}, start[2] = {2, 0}, count[2] = {1, 3};

    nh5_t f = nh5_open("example.h5", "w");
    nh5_t d = nh5_create(f, "results/x", NH5_F64, 2, dims, NULL, NULL);
    nh5_write(d, NH5_F64, NULL, NULL, NULL, x);              /* NULL: the whole dataset */
    nh5_close(d);
    nh5_close(f);

    f = nh5_open("example.h5", "r");
    d = nh5_get(f, "results/x");
    if (d < 0 || nh5_read(d, NH5_F64, start, count, NULL, row) < 0) {
        fprintf(stderr, "%s\n", nh5_errmsg());
        return 1;
    }
    printf("row 2: %g %g %g\n", row[0], row[1], row[2]);     /* row 2: 7 8 9 */
    nh5_close(d);
    nh5_close(f);
    return 0;
}
```

```shell
cc -Iinclude example.c lib/libneoh5.a -lstdc++ -lm -lpthread -o example     # -lc++ on macOS
```

The last argument of `nh5_create` sets chunks, compression and the other storage options
(`nh5_create_opts`). [include/neoh5.h](include/neoh5.h) lists and explains all functions. The API uses
plain C types only, so it is easy to call from Fortran, Rust and other languages.

Two settings affect speed:

- `nh5_set_threads(n)` sets the number of threads; 0 chooses automatically.
- `nh5_set_cache(bytes)` sets how much memory each open file may use for decoded chunks (64 MiB at first).
  Raise it if you read rows or columns across many large chunks.

## Using NeoH5 in JavaScript (WebAssembly)

NeoH5 also runs in web pages and in Node.js. Build it with [Emscripten](https://emscripten.org), or with Docker:

```shell
make wasm                            # or: sh bindings/wasm/build.sh docker
```

A page can then open a file from a web server, and download only the parts it needs:

```html
<script src="neoh5.js"></script>
<script src="neoh5-api.js"></script>
<script>
(async () => {
  const h5 = await neoh5.init();
  const f = await h5.openRemote('scan.h5');            // a URL, or a File that the user chose
  const image = await f.get('subject/image');
  const slice = await image.read([null, null, 5]);     // { data: Float64Array, shape: [200, 300] }
})();
</script>
```

It can also make and change files, with threads where the page allows them.
[bindings/wasm/README.md](bindings/wasm/README.md) describes the interface.

## Moving a program from libhdf5

Include `neoh5_hdf5.h` in place of `hdf5.h`, and link NeoH5 in place of libhdf5. The functions, types and
constants keep their HDF5 names:

```c
#include "neoh5_hdf5.h"                                      /* was: #include "hdf5.h" */

int main(void) {
    int x[6] = {1, 2, 3, 4, 5, 6};
    hsize_t dims[1] = {6};
    hid_t file = H5Fcreate("numbers.h5", H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    hid_t space = H5Screate_simple(1, dims, NULL);
    hid_t set = H5Dcreate2(file, "x", H5T_NATIVE_INT, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    H5Dwrite(set, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, H5P_DEFAULT, x);
    H5Dclose(set);
    H5Sclose(space);
    return H5Fclose(file) < 0;
}
```

- About 400 functions of HDF5 1.10 are available. If your program needs one that is not, the compiler
  tells you. The high-level libraries (Lite, Image, Table, ...) are not included.
- In the library itself the names start with `neoh5_`, so a program can use NeoH5 and libhdf5
  side by side.
- Handles work in both C APIs: you can open a file with `H5Fopen` and read from it with `nh5_read`.
- Settings that only tune how libhdf5 works inside are accepted and have no effect.

## Working with .pmat files

A `.pmat` file holds the same things as an HDF5 file (groups, arrays, attributes, links) as binary
JSON ([BJData](https://neurojson.org/bjdata/draft4)) with [JData](https://neurojson.org/jdata/draft3)
annotations. Other JData software, such as [jdai](https://github.com/NeuroJSON/jdai), reads it too.

To make one, end the file name in `.pmat`. Nothing else changes:

```python
with neoh5.File("scan.pmat", "w") as f:
    f.create_dataset("image", data=image, chunks=(50, 50, 50), compression="gzip")
    f["image"].attrs["unit"] = "mm"

with neoh5.File("scan.pmat") as f:
    print(f["image"][0, 0, :5])
```

`H5Fcreate`, `H5Fopen` and `nh5_open` work the same way. To convert data between the formats, copy
objects from one file to the other with `H5Ocopy`.

Which format should you choose?

| choose | when |
|---|---|
| `.h5` | other HDF5 software must read the file, or you need a feature that `.pmat` lacks |
| `.pmat` | you want the smallest files for many small values, the fastest compressed writing, or data that JSON-based tools can use |

A `.pmat` file compresses with Zstandard wherever you ask for compression. It cannot hold
virtual datasets, references, or opaque, bit-field and named types; creating one is an error.
[docs/pmat.md](docs/pmat.md) explains how the formats correspond and lists all limits.

## The nh5ls command line tool

`nh5ls` lists the groups, datasets and attributes of an HDF5 or `.pmat` file:

```
$ bin/nh5ls scan.h5
/
  /subject/
    /subject/age  int8 {} contiguous
    /subject/image  float8 {200,300,100} chunked
    @unit  string8 rank=0
```

The number after a type is its size in bytes.

## Supported features

| | supported | not supported |
|---|---|---|
| **Files** | reading all versions of the format, to HDF5 2.0; writing files that HDF5 1.8 and later read (virtual datasets need 1.10, `native_complex` 2.0) | parallel (MPI) I/O, SWMR |
| **Datasets** | compact, contiguous, chunked, virtual; growing; fill values; all kinds of selections | external raw data files, chunks of 4 GiB or more |
| **Filters** | deflate (gzip), LZF, shuffle, Fletcher-32, N-bit, scale-offset, and your own | SZIP |
| **Types** | integers, floating-point numbers, strings, records, enumerations, arrays, variable-length lists, complex numbers, opaque data, bit fields, references, named types | VAX floats, the reference types added in HDF5 1.12 |
| **Links** | hard, soft, external | reading groups that store their links compressed (rare) |
| **Attributes** | any size and type | |

Some things to know before you rely on it:

- **One thread at a time.** Call the library from one thread at a time; it starts its own threads for large work.
- **One program at a time.** Files are not locked. Do not let another program write a file that you have open.
- **Deleted data leaves a gap.** The space of deleted objects in an HDF5 file is not used again. Copy the
  objects to a new file to get it back.
- **Extended precision.** Floating-point numbers of 80 and 128 bits are read with the precision of a `double`.

## Performance

Time in milliseconds to write and to read, and file size in MB, for libhdf5 2.0 and NeoH5:

| data | libhdf5: write | read | MB | NeoH5 `.h5`: write | read | MB | NeoH5 `.pmat`: write | read | MB |
|---|--:|--:|--:|--:|--:|--:|--:|--:|--:|
| doubles, not compressed | 38 | 17 | 256 | 18 | 11 | 256 | 19 | 11 | 256 |
| doubles, deflate | 2079 | 341 | 59.3 | 201 | 23 | 58.3 | 33 | 10 | 35.0 |
| doubles, shuffle and deflate | 1462 | 500 | 35.2 | 81 | 12 | 34.8 | 31 | 10 | 35.0 |
| integers, shuffle and deflate | 832 | 282 | 21.2 | 48 | 6.9 | 19.8 | 8.3 | 4.3 | 19.0 |
| 10,000 small datasets | 50 | 55 | 11.3 | 23 | 14 | 10.2 | 27 | 17 | 8.1 |
| 10,000 single numbers | 45 | 53 | 3.3 | 19 | 13 | 2.2 | 21 | 14 | 0.17 |
| 200,000 strings | 11 | 17 | 10.7 | 4.8 | 5.9 | 10.7 | 7.1 | 2.7 | 4.4 |

Measured on an AMD Ryzen 7 9800X3D (8 cores, 16 threads) with files in memory. Much of the gain for
compressed data comes from using all cores, where libhdf5 uses one. With a single thread, NeoH5 still writes
deflate 1.1 to 1.8 times as fast, and uncompressed arrays take about as long as with libhdf5.
[docs/speed.md](docs/speed.md) has all 21 cases; `make bench` measures them on your computer.

To get small files and fast access:

- **Turn on `shuffle` with compression** for numbers. Files are usually smaller and faster to read.
- **Leave small arrays uncompressed.** For a few hundred numbers, chunks and compression save little or nothing.
- **Match the chunks to how you read.** A chunk is always decoded whole, so chunks should be long in the
  direction you read most.

## Compile NeoH5

| command | what it does |
|---|---|
| `make` | builds the library and `nh5ls` |
| `make test` | runs the test suite (needs Python 3 with numpy and h5py, and libhdf5 to compare with) |
| `make test-limits` | runs random tests of the code for very large arrays |
| `make wasm`, `make test-wasm` | build and test the [WebAssembly version](bindings/wasm/README.md) |
| `make bench` | compares the speed with libhdf5 |
| `make clean` | removes what was built |

Set `CXX`, `CC` and `OPT` to choose the compilers and the optimization, for example
`make CXX=clang++ CC=clang OPT=-O3`.

Two options make the library smaller; add them to `CXXFLAGS`:

- `-DNEOH5_NO_JDATA` leaves out `.pmat` files.
- `-DNEOH5_EXTERNAL_DEFLATE` uses your program's own deflate code through `neoh5_inflate_hook` and
  `neoh5_deflate_hook` (see `src/dataset.cpp`). `src/jdai` is then not needed, and `.pmat` files are left out.

Every change is built and tested on Linux (GCC, Clang, and with address and undefined-behavior checks),
macOS and Windows (MinGW-w64), and as WebAssembly in Node.js and Chrome.

## Contribution and Feedback

Please report bugs and ask for features in the
[issue tracker](https://github.com/NeuroJSON/neoh5/issues), and bring questions to the
[NeuroJSON forum](https://github.com/orgs/NeuroJSON/discussions). If a file cannot be read, the
error message and the output of `h5dump -H -p` for it help a lot.

## License and Acknowledgement

Copyright (C) 2026 Qianqian Fang. You can use NeoH5 under the BSD 3-Clause License or the GNU General
Public License version 3 or later, whichever you prefer.

- The deflate, Zstandard and byte-shuffle code in `src/jdai` comes from
  [jdai](https://github.com/NeuroJSON/jdai), by the same author and under the same licenses.
- The declarations in `include/neoh5_hdf5.h` follow the public API of HDF5, whose notice is in
  [LICENSE-HDF5.txt](LICENSE-HDF5.txt).

NeoH5 is not affiliated with or endorsed by The HDF Group. HDF5 is named only to describe the file
format and the API that it is compatible with.
