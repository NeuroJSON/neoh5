#!/usr/bin/env python3
"""Generate HDF5 test files with h5py/libhdf5 covering the format features
NeoH5 must read. usage: gen_corpus.py outdir"""
import os
import sys
import numpy as np
import h5py

out = sys.argv[1] if len(sys.argv) > 1 else "tests/data"
os.makedirs(out, exist_ok=True)
rng = np.random.default_rng(1234)


def numeric(g):
    for dt in ["i1", "u1", "<i2", ">i2", "<u2", ">u4", "<i4", ">i8", "<u8", "<f2", ">f4", "<f4", "<f8", ">f8"]:
        a = (rng.standard_normal((7, 5)) * 100).astype(dt)
        g.create_dataset("num_" + dt.replace("<", "le").replace(">", "be"), data=a)
    g.create_dataset("scalar", data=np.float64(3.25))
    g.create_dataset("empty", shape=(0, 3), dtype="i4")
    g.create_dataset("nullspace", data=h5py.Empty("f4"))
    g.create_dataset("d4", data=np.arange(2 * 3 * 4 * 5, dtype="i2").reshape(2, 3, 4, 5))
    g.create_dataset("bool", data=np.array([True, False, True]))
    g.create_dataset("cplx", data=(rng.standard_normal(6) + 1j * rng.standard_normal(6)))


def layouts(g):
    a = rng.integers(0, 1000, (37, 23)).astype("i4")
    g.create_dataset("contig", data=a)
    g.create_dataset("chunked", data=a, chunks=(8, 5))
    g.create_dataset("gzip", data=a, chunks=(10, 10), compression="gzip", compression_opts=6)
    g.create_dataset("shuf_gzip", data=a, chunks=(9, 7), compression="gzip", shuffle=True)
    g.create_dataset("fletcher", data=a, chunks=(16, 16), fletcher32=True, shuffle=True, compression="gzip")
    g.create_dataset("unlim", data=a, chunks=(4, 4), maxshape=(None, 23))
    g.create_dataset("unlim2", data=a, chunks=(5, 6), maxshape=(None, None), compression="gzip")
    g.create_dataset("sparse", shape=(50, 40), dtype="f8", chunks=(10, 10), fillvalue=-1.5)
    g["sparse"][10:20, 10:20] = 7
    g.create_dataset("fill_contig", shape=(6,), dtype="i4", fillvalue=42)
    big = np.arange(200000, dtype="f4")
    g.create_dataset("manychunks", data=big, chunks=(100,), compression="gzip")
    sid = h5py.h5s.create_simple((10,))
    pl = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
    pl.set_layout(h5py.h5d.COMPACT)
    ds = h5py.h5d.create(g.id, b"compact", h5py.h5t.STD_I32LE, sid, pl)
    ds.write(h5py.h5s.ALL, h5py.h5s.ALL, np.arange(10, dtype="i4"))


def types(g):
    g.create_dataset("fixstr", data=np.array([b"hello", b"wo", b"", b"abcdefgh"], dtype="S8"))
    g.create_dataset("vstr", data=np.array(["alpha", "", "gamma delta", "ünïcødé"], dtype=h5py.string_dtype()))
    g.create_dataset("vstr_ascii", data=np.array([b"x", b"yy"], dtype=h5py.string_dtype("ascii")))
    g.create_dataset("vstr2d", data=np.array([["a", "bb"], ["ccc", "dddd"]], dtype=h5py.string_dtype()), chunks=(1, 2), compression="gzip")
    for pad, nm in [(h5py.h5t.STR_NULLTERM, "nullterm"), (h5py.h5t.STR_NULLPAD, "nullpad"), (h5py.h5t.STR_SPACEPAD, "spacepad")]:
        t = h5py.h5t.C_S1.copy()
        t.set_size(6)
        t.set_strpad(pad)
        sid = h5py.h5s.create_simple((3,))
        ds = h5py.h5d.create(g.id, ("str_" + nm).encode(), t, sid)
        raw = {"nullterm": b"ab\0\0\0\0xyz\0\0\0q\0\0\0\0\0", "nullpad": b"ab\0\0\0\0xyzuvwq\0\0\0\0\0",
               "spacepad": b"ab    xyzuvwq     "}[nm]
        ds.write(h5py.h5s.ALL, h5py.h5s.ALL, np.frombuffer(raw, dtype="S6"), mtype=t)
    cdt = np.dtype([("a", "i4"), ("b", "f8"), ("c", "S5"), ("d", "<u2", (2, 3)), ("e", [("x", "f4"), ("y", "i1")])])
    c = np.zeros(4, dtype=cdt)
    c["a"] = [1, 2, 3, 4]
    c["b"] = [0.5, 1.5, 2.5, 3.5]
    c["c"] = [b"ab", b"cde", b"", b"fghij"]
    c["d"] = np.arange(24).reshape(4, 2, 3)
    c["e"]["x"] = [1.25, 2, 3, 4]
    c["e"]["y"] = [-1, -2, 3, 4]
    g.create_dataset("compound", data=c)
    vdt = np.dtype([("name", h5py.string_dtype()), ("val", "f8")])
    v = np.array([("one", 1.0), ("two", 2.0)], dtype=vdt)
    g.create_dataset("compound_vstr", data=v)
    edt = h5py.enum_dtype({"RED": 0, "GREEN": 1, "BLUE": 42}, basetype="i2")
    g.create_dataset("enum", data=np.array([0, 1, 42, 1], dtype="i2"), dtype=edt)
    arr = g.create_dataset("array", shape=(5,), dtype=np.dtype(("f4", (2, 3))))
    arr[...] = np.arange(30, dtype="f4").reshape(5, 2, 3)
    vl = h5py.vlen_dtype("i4")
    d = g.create_dataset("vlen_int", (3,), dtype=vl)
    d[0] = [1, 2, 3]
    d[1] = []
    d[2] = np.arange(10)
    g.create_dataset("opaque", data=np.array([b"\x01\x02\x03\x04"] * 3, dtype="V4"))
    g["refs_target"] = np.arange(3)
    r = g.create_dataset("objref", (2,), dtype=h5py.ref_dtype)
    r[0] = g["refs_target"].ref
    r[1] = g.ref


def attrs(o, n=4):
    o.attrs["int"] = 7
    o.attrs["float_arr"] = np.array([1.5, 2.5, 3.5])
    o.attrs["str"] = "a vlen string attr"
    o.attrs["fixstr"] = np.bytes_(b"fixed")
    o.attrs["strs"] = np.array(["x", "yz"], dtype=h5py.string_dtype())
    o.attrs["mat"] = np.arange(6, dtype="i8").reshape(2, 3)
    o.attrs["cmp"] = np.array([(1, 2.0)], dtype=[("p", "i4"), ("q", "f8")])
    for i in range(n):
        o.attrs["extra%02d" % i] = i


def tree(f):
    g = f.create_group("a/b/c")
    g["leaf"] = np.arange(5)
    f["a/soft"] = h5py.SoftLink("/a/b/c/leaf")
    f["a/ext"] = h5py.ExternalLink("other.h5", "/x")
    f["a/hard2"] = f["a/b/c/leaf"]
    f["named_t"] = np.dtype([("u", "i4"), ("v", "f4")])
    ds = f.create_dataset("uses_named", (3,), dtype=f["named_t"])
    ds[...] = np.array([(1, 2), (3, 4), (5, 6)], dtype=ds.dtype)


def build(path, libver, ubsize=0, dense=False):
    kw = {"libver": libver}
    if ubsize:
        kw["userblock_size"] = ubsize
    with h5py.File(path, "w", **kw) as f:
        numeric(f.create_group("numeric"))
        layouts(f.create_group("layouts"))
        types(f.create_group("types"))
        tree(f)
        attrs(f)
        attrs(f["layouts/gzip"], 20 if dense else 2)
        attrs(f["a/b"], 3)
        if dense:
            g = f.create_group("many")
            for i in range(300):
                g.create_group("g%03d" % i) if i % 3 == 0 else g.create_dataset("d%03d" % i, data=[i])
            t = f.create_group("ordered", track_order=True)
            for nm in ["zeta", "alpha", "mid"]:
                t[nm] = 1
            f["layouts"].attrs["bigattr"] = np.arange(20000, dtype="f8")
            # chunk index variants under the 1.10 format
            L = f.create_group("idx")
            a = rng.integers(0, 50, (100, 64)).astype("i4")
            L.create_dataset("single", data=a, chunks=(100, 64))
            L.create_dataset("single_gz", data=a, chunks=(100, 64), compression="gzip")
            L.create_dataset("farray", data=a, chunks=(10, 8))
            L.create_dataset("farray_gz", data=a, chunks=(10, 8), compression="gzip")
            L.create_dataset("farray_paged", data=np.arange(5000, dtype="i2"), chunks=(2,))
            L.create_dataset("earray", data=a, chunks=(3, 8), maxshape=(None, 64))
            L.create_dataset("earray_gz", data=a, chunks=(3, 8), maxshape=(None, 64), compression="gzip")
            L.create_dataset("earray_unlim1", data=a, chunks=(10, 3), maxshape=(100, None))
            L.create_dataset("earray_big", data=np.arange(300000, dtype="i4"), chunks=(7,), maxshape=(None,))
            L.create_dataset("bt2", data=a, chunks=(9, 9), maxshape=(None, None))
            L.create_dataset("bt2_gz", data=a, chunks=(9, 9), maxshape=(None, None), compression="gzip", shuffle=True)
            sid = h5py.h5s.create_simple((40, 30))
            pl = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
            pl.set_chunk((7, 7))
            pl.set_alloc_time(h5py.h5d.ALLOC_TIME_EARLY)
            ds = h5py.h5d.create(L.id, b"implicit", h5py.h5t.STD_I32LE, sid, pl)
            ds.write(h5py.h5s.ALL, h5py.h5s.ALL, np.arange(1200, dtype="i4").reshape(40, 30))


build(os.path.join(out, "earliest.h5"), "earliest")
build(os.path.join(out, "latest.h5"), "latest", dense=True)
build(os.path.join(out, "v18.h5"), ("v108", "v108"), dense=True)
build(os.path.join(out, "userblock.h5"), "earliest", ubsize=512)
with h5py.File(os.path.join(out, "other.h5"), "w") as f:
    f["x"] = np.arange(3)
print("corpus written to", out)
