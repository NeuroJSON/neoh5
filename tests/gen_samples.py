#!/usr/bin/env python3
"""Small files with every kind of metadata, for damage_test.c. usage: gen_samples.py directory
Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later"""
import os
import sys
import h5py
import numpy as np
from h5py import h5d, h5p, h5s, h5t

out = sys.argv[1]
os.makedirs(out, exist_ok=True)


def new(name, libver="latest", **kw):
    return h5py.File(os.path.join(out, name), "w", libver=libver, **kw)


for ver in ("earliest", "latest"):
    with new("tree_%s.h5" % ver, ver) as f:
        g = f.create_group("g")
        for i in range(3):
            g["d%d" % i] = np.int16(i)
        f["soft"] = h5py.SoftLink("/g/d1")
        f["far"] = h5py.ExternalLink("none.h5", "/x")
        f["t"] = np.dtype([("a", "<i4"), ("b", ">f8", (2, 3)), ("c", "S5")])
        f["rec"] = np.zeros(2, [("a", "<i4"), ("b", ">f8", (2, 3)), ("c", "S5")])
        f["rec"].attrs["unit"] = "mm"
        f["s"] = ["one", "three"]
        f["l"] = np.array([np.arange(2), np.arange(3)], dtype=h5py.vlen_dtype("i4"))
        f["e"] = np.array([1, 0], dtype=h5py.enum_dtype({"no": 0, "yes": 1}))
        f["v"] = np.void(b"abcdef")
        f["r"] = np.array([f["s"].ref, f["l"].ref], dtype=h5py.ref_dtype)
        f["rr"] = np.array([f["rec"].regionref[0:1]], dtype=h5py.regionref_dtype)
        f["z"] = h5py.Empty("f4")
    with new("index_%s.h5" % ver, ver) as f:
        f.create_dataset("plain", data=np.arange(12), chunks=(4,))
        f.create_dataset("packed", data=np.arange(12), chunks=(4,), compression=1, shuffle=True, fletcher32=True)
        f.create_dataset("one", data=np.arange(5), chunks=(5,), compression="lzf")
        f.create_dataset("grow", data=np.arange(40), chunks=(1,), maxshape=(None,))
        f.create_dataset("grow2", data=np.arange(40).reshape(4, 10), chunks=(2, 2), maxshape=(None, None), fillvalue=3)
        f.create_dataset("so", data=np.arange(12), chunks=(6,), scaleoffset=0)
        t = h5t.STD_I32LE.copy()
        t.set_precision(20)
        pl = h5p.create(h5p.DATASET_CREATE)
        pl.set_chunk((5,))
        pl.set_filter(5, 0, ())
        h5d.create(f.id, b"bits", t, h5s.create_simple((5,)), pl).write(h5s.ALL, h5s.ALL, np.arange(5, dtype="i4"))
        pl = h5p.create(h5p.DATASET_CREATE)
        pl.set_chunk((5,))
        pl.set_alloc_time(h5d.ALLOC_TIME_EARLY)
        h5d.create(f.id, b"implicit", h5t.STD_I32LE, h5s.create_simple((9,)), pl)

with new("dense.h5") as f:          # fractal heaps and version 2 B-trees, for links and attributes
    g = f.create_group("many", track_order=True)
    for i in range(12):
        g["link%02d" % i] = h5py.SoftLink("/a/b/%d" % i)
    d = f.create_dataset("d", data=1, track_order=True)
    for i in range(10):
        d.attrs["a%02d" % i] = np.arange(i)
    d.attrs["big"] = np.zeros(9000)
with new("pages.h5") as f:          # an index with pages and super blocks, few chunks in it
    for k, n, most in (("x", 400, None), ("y", 1100, 1100)):
        d = f.create_dataset(k, shape=(n,), dtype="i2", chunks=(1,), maxshape=(most,))
        d[:3], d[90:93], d[n - 2:] = 1, 2, 3
with new("virtual.h5") as f:
    f["a"] = np.arange(6)
    for k, (v, s) in enumerate([((slice(None),), (slice(None),)), ((slice(0, h5s.UNLIMITED),), (slice(0, h5s.UNLIMITED),))]):
        lay = h5py.VirtualLayout((6,), "i8", maxshape=(None,) if k else None)
        lay[v] = h5py.VirtualSource(".", "a", (6,), "i8", maxshape=(None,))[s]
        f.create_virtual_dataset("v%d" % k, lay, fillvalue=-1)
