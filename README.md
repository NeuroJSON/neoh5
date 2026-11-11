# NeoH5

A compact, independent implementation of the HDF5 file format in C++11. It reads and writes
HDF5 files without the HDF5 library.

- **Native C API**: `include/neoh5.h`
- **HDF5-compatible C API** (HDF5 1.10 level): `include/neoh5_hdf5.h`. The functions are exported
  with a `neoh5_` prefix and mapped by macros, so NeoH5 can share a process with libhdf5.
- **Python binding** (ctypes): `bindings/python/neoh5`

## Build

```
make            # static and shared library, and the nh5ls tool (uses zlib)
make MINIZ=1    # the same with the bundled miniz instead of zlib
make test       # the test suite (needs python3, h5py, numpy and libhdf5)
```

A program that already has a zlib-stream codec can compile `src/*.cpp` with
`-DNEOH5_EXTERNAL_DEFLATE` and supply `neoh5_inflate_hook` and `neoh5_deflate_hook`
(see `src/dataset.cpp`); `src/zmat` is then not needed.

## License

Copyright (c) 2026 Qianqian Fang.

NeoH5 is dual-licensed under **BSD-3-Clause OR GPL-3.0-or-later**: use it under either license,
at your option. See `LICENSE-BSD.txt` and `LICENSE-GPL.txt`. The bundled miniz keeps its own
license (`src/zmat/NOTICE.md`), and the declarations in `include/neoh5_hdf5.h` follow HDF5's
public API, whose notice is in `LICENSE-HDF5.txt`.

NeoH5 is not affiliated with or endorsed by The HDF Group. HDF5 is named only to describe the
file format and the API it is compatible with.
