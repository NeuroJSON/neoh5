# NeoH5

A compact, independent implementation of the HDF5 file format in C++11. It reads and writes
HDF5 files without the HDF5 library, and JData files (`.pmat`) with the same calls. All of it is
one library of about 28,000 lines without dependencies. Most operations are 2 to 50 times faster
than with libhdf5: see [docs/speed.md](docs/speed.md).

- **Native C API**: `include/neoh5.h`
- **HDF5-compatible C API** (HDF5 1.10 level): `include/neoh5_hdf5.h`. The functions are exported
  with a `neoh5_` prefix and mapped by macros, so NeoH5 can share a process with libhdf5.
- **Python binding** (ctypes): `bindings/python/neoh5`

## What it supports

- **Files** in every version of the format, from the original one to that of HDF5 2.0: all
  superblocks, object headers, group and link forms, and all chunk indexes. New files use the
  format of HDF5 1.8, which every later version reads (virtual datasets need 1.10, the native
  complex type 2.0).
- **Datasets**: compact, contiguous, chunked and virtual; resizing; hyperslab, point and combined
  selections; fill values. Chunks are read, written and compressed in parallel threads. Chunks used in
  part stay in memory (`nh5_set_cache`), so rows can be read or appended one at a time.
- **Virtual datasets**: any mapping, unlimited selections that grow with a source, numbered
  sources (`%b`); reading, writing through to the sources, and creating.
- **Filters**: deflate, shuffle, Fletcher-32, N-bit, scale-offset and LZF, and filters that a
  program registers (`nh5_register_filter`, `H5Zregister`).
- **Datatypes**: integers and floating-point numbers of any layout up to 64-bit integers and
  128-bit floats, strings, bit fields, opaque data, records, enumerations, arrays,
  variable-length data, object and region references, and the complex numbers of HDF5 2.0;
  committed types.
- **JData files** in binary form (BJData): a file whose name ends in `.pmat` is created as one, and
  every call reads and changes it like an HDF5 file. Groups, arrays in every layout, records,
  enumerations, strings, attributes and links; compressed with zstd, which makes smaller files.
  Objects can be copied between the two formats.
  [docs/pmat.md](docs/pmat.md) describes how the two formats correspond.
- **Attributes** of any size, **links** (hard, soft and external), comments, and shared message
  tables (reading).

## Limits

- No SZIP filter, external raw data files (`H5Pset_external`), VAX floats or the reference types
  that came with HDF5 1.12. A chunk of a filter that is not available is an error, not raw data.
- Groups that store their links compressed (a filter set on the group itself, which is rare) cannot
  be read; opening a link in one is an error.
- 128-bit and 80-bit floats are read as `double`, the precision they are converted through.
- JData files cannot hold virtual datasets, references, and opaque or named types
  ([all limits](docs/pmat.md#8-limits)). Those in JSON text or compressed with lz4 or lzma cannot
  be read.
- No parallel (MPI) I/O and no SWMR mode, and files are not locked: other programs must not
  write a file at the same time.
- Calls are not thread-safe: use the library from one thread at a time. It uses threads itself.
- Space freed by deleting or rewriting objects is not used again; copy the file to reclaim it.
- Chunks are smaller than 4 GiB. In objects in the format before HDF5 1.8, attributes are
  smaller than 64 KiB.
- The HDF5-compatible API has about 400 of HDF5 1.10's functions, not all, and none of the
  high-level libraries (Lite, Image, Table, ...). A program that needs a missing one does not
  compile.
- Settings that tune how libhdf5 works (caches, buffers, alignment, library version bounds, the
  sizes of old-style group nodes) are accepted and have no effect. So is the choice of a file
  driver: a file of the core driver is an ordinary file, also when it asks not to be saved.

## Python

```python
import neoh5
with neoh5.File("data.h5", "w") as f:
    f.create_dataset("a/b", data=x, chunks=(100, 100), compression="gzip")   # or "lzf"
    f["a/b"].attrs["unit"] = "mm"
    f.create_virtual("all", (3, 50), "f8",
                     [((i,), "part%d.h5" % i, "x", (50,), None) for i in range(3)])
```

`create_dataset` also takes `shuffle`, `fletcher32`, `nbit`, `scaleoffset`, `fillvalue`,
`maxshape` and `native_complex`. The last stores complex numbers in HDF5 2.0's own datatype; the
default is a record with the members `r` and `i`, which all versions of HDF5 read.

## Build

```
make            # static and shared library, and the nh5ls tool
make test       # the test suite (needs python3, h5py, numpy and libhdf5)
make test-limits  # random tests of the paths for large arrays
make bench      # speed, next to libhdf5
```

A program that already has a zlib-stream codec can compile `src/*.cpp` with
`-DNEOH5_EXTERNAL_DEFLATE` and supply `neoh5_inflate_hook` and `neoh5_deflate_hook`
(see `src/dataset.cpp`); `src/jdai` is then not needed, and JData files are not supported.

## License

Copyright (c) 2026 Qianqian Fang.

NeoH5 is dual-licensed under **BSD-3-Clause OR GPL-3.0-or-later**: use it under either license,
at your option. See `LICENSE-BSD.txt` and `LICENSE-GPL.txt`. The deflate, Zstandard
and byte-shuffle code in `src/jdai` comes from [jdai](https://github.com/NeuroJSON/jdai), by the same author under the
same licenses (`tools/import_jdai.py` updates it). The declarations in `include/neoh5_hdf5.h` follow HDF5's
public API, whose notice is in `LICENSE-HDF5.txt`.

NeoH5 is not affiliated with or endorsed by The HDF Group. HDF5 is named only to describe the
file format and the API it is compatible with.
