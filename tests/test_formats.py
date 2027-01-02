#!/usr/bin/env python3
"""Old and unusual forms of the format, damaged chunks, and limits; each checked against h5py
(libhdf5). usage: test_formats.py workdir
Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later"""
import ctypes as C
import os
import shutil
import struct
import sys
import numpy as np
import h5py
from h5py import h5d, h5p, h5r, h5s, h5t

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, "..", "bindings", "python"))
import neoh5  # noqa: E402

work = sys.argv[1] if len(sys.argv) > 1 else "neoh5_formats"
os.makedirs(work, exist_ok=True)
fails = []
rng = np.random.default_rng(5)
lib = neoh5.lib


def ok(cond, what):
    print("  %-66s %s" % (what, "ok" if cond else "FAIL"))
    if not cond:
        fails.append(what)


def attempt(what, fn):
    try:
        ok(bool(fn()), what)
    except Exception as e:
        ok(False, "%s [%s: %s]" % (what, type(e).__name__, str(e)[:120]))


def refused(what, fn, words):
    try:
        fn()
        ok(False, what + " [no error]")
    except Exception as e:
        ok(words in str(e), what + ("" if words in str(e) else " [%s]" % str(e)[:120]))


def path(name):
    return os.path.join(work, name)


def same(p):
    """every dataset of a file is the same with both libraries"""
    with h5py.File(p, "r") as h, neoh5.File(p) as f:
        return len(h) > 0 and all(np.array_equal(h[k][()], f[k][()]) for k in h)


# ------------------------------------------------------------------------------------------
def patched(name, make, change):
    """a file of the old format, whose object headers are changed message by message:
    change(type, body) gives the new type and body"""
    p = path(name)
    with h5py.File(p, "w", libver="earliest") as h:
        make(h)
        at = [h5py.h5o.get_info(h[k].id).addr for k in h]
        want = {k: h[k][()] for k in h}
    b = bytearray(open(p, "rb").read())
    for a in at:
        count, size = struct.unpack_from("<2xHxxxxI", b, a)
        q = a + 16
        while q < a + 16 + size:
            t, n = struct.unpack_from("<HH", b, q)
            r = change(t, bytes(b[q + 8:q + 8 + n]))
            if r:
                assert len(r[1]) <= n
                struct.pack_into("<H", b, q, r[0])
                b[q + 8:q + 8 + n] = r[1].ljust(n, b"\0")
            q += 8 + n
    open(p, "wb").write(b)
    with neoh5.File(p) as f:
        good = all(np.array_equal(f[k][()], want[k]) for k in want)
    with h5py.File(p, "r") as h:
        return good and all(np.array_equal(h[k][()], want[k]) for k in want)


def old_layout(ver):
    def change(t, body):
        if t != 8:
            return None
        if body[1] == 1:            # contiguous: one dimension of 6 elements
            return 8, struct.pack("<BBB5xQI", ver, 1, 1, struct.unpack_from("<Q", body, 2)[0], 6)
        nd = body[2]
        return 8, struct.pack("<BBB5xQ", ver, nd, 2, struct.unpack_from("<Q", body, 3)[0]) + body[11:11 + 4 * nd]
    return change


def old_forms():
    print("== old forms of the messages")

    def data(h):
        h["plain"] = np.arange(6, dtype="<i4")
        h.create_dataset("chunks", data=np.arange(7, dtype="<f8"), chunks=(3,))
    attempt("version 1 of the layout", lambda: patched("layout1.h5", data, old_layout(1)))
    attempt("version 2 of the layout", lambda: patched("layout2.h5", data, old_layout(2)))

    def filled(h):
        h.create_dataset("f", shape=(5,), dtype="<i4", fillvalue=7)
    attempt("the old fill value message", lambda: patched("fill.h5", filled, lambda t, b: (0, b"") if t == 5 else None))
    for name in ("sizes_old", "sizes_new", "edges"):
        p = path(name + ".h5")
        shutil.copy(os.path.join(here, "reference", name + ".h5"), p)
        attempt(name + ": read", lambda: same(p))
        with neoh5.File(p, "r+") as f:
            for k in list(f.keys())[:2]:
                f[k][1:3] = f[k][5:7]
            f["added"] = np.arange(3)
        attempt(name + ": changed", lambda: same(p))
    with neoh5.File(p, "r+") as f:
        f["grows"].resize((13, 11))
        f["grows"][11, 2] = 5
    attempt("edges: grown", lambda: same(p))
    for late in (h5d.ALLOC_TIME_LATE, h5d.ALLOC_TIME_EARLY):
        p = path("late.h5")
        with h5py.File(p, "w") as h:
            for k, fill in (("a", 0), ("b", 9)):
                pl = h5p.create(h5p.DATASET_CREATE)
                pl.set_alloc_time(late)
                pl.set_fill_value(np.array(fill, "i4"))
                h5d.create(h.id, k.encode(), h5t.STD_I32LE, h5s.create_simple((6,)), pl)
            h["c"] = np.zeros(0)
        with neoh5.File(p, "r+") as f:
            f["a"][1:3] = np.array([4, 5], "i4")
            f["b"][:] = np.arange(6, dtype="i4")
        attempt("space allocated by the first write", lambda: same(p))
        with h5py.File(p) as h:
            ok(list(h["a"][()]) == [0, 4, 5, 0, 0, 0] and list(h["b"][()]) == list(range(6)), "  and filled")


# ------------------------------------------------------------------------------------------
def halves():
    print("== half floats, halfway cases rounded away from zero as libhdf5 does")
    a = np.concatenate([np.arange(65536, dtype="<u2").view("<f2").astype("f8"), rng.standard_normal(5000) * 10.0 ** rng.integers(-9, 6, 5000),
                        [2.0**-25, 2.0**-25 * 1.0000001, 65519.999, 65520, 1 + 2.0**-11, 1 + 3 * 2.0**-11, 1 + 2.0**-11 + 2.0**-40]])
    a = a[~np.isnan(a)]
    with np.errstate(over="ignore", invalid="ignore"):
        e = np.maximum(np.frexp(np.where(np.isinf(a), 1, a))[1] - 1, -14)
        want = np.copysign(np.floor(np.ldexp(np.abs(a), 10 - e) + 0.5) * np.ldexp(1.0, e - 10), a).astype("f2")
    p = path("half.h5")
    with neoh5.File(p, "w") as f:
        for k in ("<f2", ">f2"):
            d = f.create_dataset(k, shape=a.shape, dtype=k)
            ok(lib.nh5_write(d.id, neoh5._type_for(np.dtype("f8")), None, None, None, a.ctypes.data) == 0, "write %s" % k)
            for t in ("f4", "f8", "i4"):
                r = np.zeros(a.shape, t)
                src = want if t != "i4" else np.nan_to_num(want.astype("f8"), posinf=2**31 - 1, neginf=-2**31)
                ok(lib.nh5_read(d.id, neoh5._type_for(r.dtype), None, None, None, r.ctypes.data) == 0
                   and np.array_equal(r, src.astype(t)), "  read it as %s" % t)
    with h5py.File(p, "r") as h:
        ok(all(np.array_equal(h[k][()], want) for k in h), "libhdf5 reads the same")


# ------------------------------------------------------------------------------------------
def limits():
    print("== creation: chunk sizes, and what is refused")
    p = path("limits.h5")
    with neoh5.File(p, "w") as f:
        for k, (shape, mx) in enumerate([((2000, 700), None), ((5,), (None,)), ((3, 4), (None, 4)), ((1,), (None,))]):
            a = rng.random(shape)
            f.create_dataset("auto%d" % k, data=a, maxshape=mx, compression=1)
            c = f["auto%d" % k].chunks
            ok(len(c) == len(shape) and np.prod(c) * 8 <= 2**20, "chunks %s for %s" % (c, shape))
        big = np.zeros(2, "S2000000")
        big[1] = b"x" * 1999999
        f.create_dataset("wide", data=big, chunks=True)
        f.create_dataset("compact", data=np.arange(5), layout=0)
        f.create_dataset("compact2", shape=(3,), dtype="i4", fillvalue=4, layout=0)
        refused("a large compact dataset", lambda: f.create_dataset("x", shape=(70000,), dtype="u1", layout=0), "64 KiB")
        refused("compact and compressed", lambda: lowopts(f, 0, deflate=3), "must be chunked")
        refused("a chunked scalar", lambda: f.create_dataset("x", shape=(), dtype="f8", compression=2), "scalar")
        refused("a chunk of zero", lambda: f.create_dataset("x", shape=(4,), chunks=(0,)), "positive")
        refused("a chunk beyond the largest extent", lambda: f.create_dataset("x", shape=(4,), chunks=(9,)), "exceeds")
        refused("more bytes than an address holds", lambda: f.create_dataset("x", shape=(2**61, 4)), "too large")
        refused("the same, in chunks", lambda: f.create_dataset("x", shape=(2**61, 4), chunks=(2**30, 4)), "")
        d = f["compact"]
        d.resize((5,))
        refused("resizing what is not chunked", lambda: d.resize((6,)), "exceeds")
        refused("beyond the largest extent", lambda: f["auto2"].resize((3, 5)), "")
        refused("scale-offset for text", lambda: f.create_dataset("x", data=np.array([b"abc"]), scaleoffset=0), "scale-offset")
        refused("scale-offset for records",
                lambda: f.create_dataset("x", data=np.zeros(2, [("a", "i4"), ("b", "O")]).astype([("a", "i4"), ("b", "i4")]), scaleoffset=0), "a:")
    attempt("libhdf5 reads the rest", lambda: same(p))


def lowopts(f, layout, deflate=-1):
    o = neoh5.CreateOpts()
    o.layout, o.deflate = layout, deflate
    return neoh5._ck(lib.nh5_create(f.id, b"x", neoh5._type_for(np.dtype("f8")), 1, neoh5._u64([4]), None, C.byref(o)))


# ------------------------------------------------------------------------------------------
def packed_records():
    print("== N-bit packing of records and arrays")
    t20, t11 = h5t.STD_I32LE.copy(), h5t.STD_U16BE.copy()
    t20.set_precision(20)
    t11.set_precision(11)
    t11.set_offset(2)
    rec = h5t.create(h5t.COMPOUND, 4 + 2 + 8 + 12)
    rec.insert(b"a", 0, t20)
    rec.insert(b"b", 4, t11)
    rec.insert(b"c", 6, h5t.IEEE_F64LE)
    rec.insert(b"d", 14, h5t.array_create(t20, (3,)))
    dt = np.dtype([("a", "<i4"), ("b", "<u2"), ("c", "<f8"), ("d", "<i4", (3,))])
    a = np.zeros(40, dt)
    a["a"], a["b"], a["c"], a["d"] = rng.integers(-9999, 9999, 40), rng.integers(0, 2047, 40), rng.random(40), rng.integers(-99, 99, (40, 3))
    p = path("nbit.h5")
    with h5py.File(p, "w") as h:
        for name, t, v in (("rec", rec, a), ("arr", h5t.array_create(t20, (3,)), a["d"])):
            pl = h5p.create(h5p.DATASET_CREATE)
            pl.set_chunk((16,))
            pl.set_filter(5, 0, ())
            d = h5d.create(h.id, name.encode(), t, h5s.create_simple((40,)), pl)
            v = np.ascontiguousarray(v)
            d.write(h5s.ALL, h5s.ALL, v, mtype=h5t.py_create(dt if name == "rec" else np.dtype(("<i4", (3,)))))
        small = h["rec"].id.get_storage_size()
    with neoh5.File(p) as f:
        r = f["rec"][()]
        ok(all(np.array_equal(r[k], a[k]) for k in dt.names), "read a record")
        ok(np.array_equal(f["arr"][()], a["d"]), "read an array")
    shutil.copy(p, path("nbit2.h5"))
    with neoh5.File(path("nbit2.h5"), "r+") as f:
        f["rec"][:] = a[::-1]
    with h5py.File(path("nbit2.h5"), "r") as h:
        r = h["rec"][()]
        ok(all(np.array_equal(r[k], a[k][::-1]) for k in dt.names) and h["rec"].id.get_storage_size() == small, "write a record")


# ------------------------------------------------------------------------------------------
def chunks():
    print("== damaged chunks")
    a = np.arange(4000, dtype="<i4") // 7
    p = path("chunks.h5")
    kinds = {"deflate": dict(compression=6), "fletcher32": dict(fletcher32=True), "lzf": dict(compression="lzf"),
             "scaleoffset": dict(scaleoffset=0), "shuffle": dict(shuffle=True), "all": dict(shuffle=True, compression=6, fletcher32=True)}
    with h5py.File(p, "w") as h:
        for k, kw in kinds.items():
            h.create_dataset(k, data=a, chunks=(1000,), **kw)
        t = h5t.STD_I32LE.copy()
        t.set_precision(17)
        pl = h5p.create(h5p.DATASET_CREATE)
        pl.set_chunk((1000,))
        pl.set_filter(5, 0, ())
        h5d.create(h.id, b"nbit", t, h5s.create_simple((4000,)), pl).write(h5s.ALL, h5s.ALL, a)
    attempt("intact", lambda: same(p))
    for k in list(kinds) + ["nbit"]:
        for how in ("short", "empty", "noise"):
            q = path("chunk_bad.h5")
            shutil.copy(p, q)
            with h5py.File(q, "r+") as h:
                raw = h[k].id.read_direct_chunk((1000,))[1]
                new = {"short": raw[:len(raw) // 2], "empty": raw[:1], "noise": rng.bytes(len(raw))}[how]
                h[k].id.write_direct_chunk((1000,), new)
            with neoh5.File(q) as f:
                try:
                    r = f[k][()]
                    what = "gives values"
                    good = how == "noise" and k not in ("deflate", "fletcher32", "all") and len(r) == 4000
                except neoh5.NeoH5Error:
                    what = "is refused"
                    good = True
                ok(good and np.array_equal(f[k][:1000], a[:1000]), "%s, %s chunk: %s" % (k, how, what))
    # an intact chunk that holds more than its dataset says
    q = path("chunk_long.h5")
    with h5py.File(q, "w") as h:
        d = h.create_dataset("x", shape=(8,), dtype="<i4", chunks=(4,), compression=1)
        d.id.write_direct_chunk((0,), __import__("zlib").compress(np.arange(100000, dtype="<i4").tobytes()))
    with neoh5.File(q) as f:
        attempt("a chunk with too many elements", lambda: list(f["x"][:4]) == [0, 1, 2, 3])
    # an index that can be read in part only is an error each time, and not chunks that were never written
    q = path("chunk_index.h5")
    with h5py.File(q, "w", libver=("v110", "v110")) as h:
        h.create_dataset("x", data=np.arange(3000), chunks=(2,), maxshape=(None,))
    with open(q, "r+b") as raw:
        at = raw.read().rindex(b"EADB")
        raw.seek(at)
        raw.write(b"none")
    with neoh5.File(q) as f:
        for k in ("once", "twice"):
            refused("a damaged chunk index, read " + k, lambda: f["x"][()], "bad")
        d = f["x"]
        for k in ("once", "twice"):
            refused("the same dataset, read " + k, lambda: d[()], "bad")
    # a packed chunk cannot ask for more memory than a chunk of its dataset has
    q = path("chunk_wide.h5")
    with h5py.File(q, "w") as h:
        h5d.create(h.id, b"x", t, h5s.create_simple((4000,)), pl).write(h5s.ALL, h5s.ALL, a)
    with open(q, "r+b") as raw:
        b = bytearray(raw.read())
        k = b.index(struct.pack("<III", 1000, 1, 4))    # the filter's parameters: elements, class, size
        b[k:k + 4] = struct.pack("<I", 1400)
        raw.seek(0)
        raw.write(b)
    with neoh5.File(q) as f:
        refused("a packed chunk larger than a chunk", lambda: f["x"][()], "packed chunk")


# ------------------------------------------------------------------------------------------
def selections():
    print("== selections kept in region references")
    lib.neoh5_H5Rget_region.restype = C.c_int64
    lib.neoh5_H5Rget_region.argtypes = [C.c_int64, C.c_int, C.c_void_p]
    for f in ("H5Sget_select_npoints", "H5Sget_select_elem_npoints", "H5Sget_select_hyper_nblocks"):
        getattr(lib, "neoh5_" + f).restype = C.c_int64
        getattr(lib, "neoh5_" + f).argtypes = [C.c_int64]
    for g in ("H5Sget_select_elem_pointlist", "H5Sget_select_hyper_blocklist"):
        getattr(lib, "neoh5_" + g).argtypes = [C.c_int64, C.c_uint64, C.c_uint64, C.c_void_p]
    for ver in ("earliest", "latest"):
        p = path("region_%s.h5" % ver)
        pts = np.array([[0, 1], [5, 6], [2, 2]])
        with h5py.File(p, "w", libver=ver) as h:
            h["d"] = np.arange(56).reshape(8, 7)
            s = []
            for k in range(5):
                x = h5s.create_simple((8, 7))
                if k == 0:
                    x.select_elements(pts)
                elif k == 1:
                    x.select_hyperslab((1, 0), (2, 2), (3, 3), (1, 2))
                elif k == 2:
                    x.select_hyperslab((1, 0), (2, 2))
                    x.select_hyperslab((4, 3), (3, 3), op=h5s.SELECT_OR)
                elif k == 3:
                    x.select_none()
                s.append(x)
            want = [(x.get_select_npoints(), x.get_select_elem_pointlist() if k == 0 else x.get_select_hyper_blocklist() if k in (1, 2) else None)
                    for k, x in enumerate(s)]
            r = h.create_dataset("r", (5,), dtype=h5py.regionref_dtype)
            for k, x in enumerate(s):
                r[k] = h5r.create(h["d"].id, b".", h5r.DATASET_REGION, x)
        with neoh5.File(p) as f:
            d = f["r"]
            t = lib.nh5_type_of(d.id)
            size = 12
            buf = np.zeros(5 * 64, "u1")
            attempt("%s: read the references" % ver, lambda: lib.nh5_read(d.id, t, None, None, None, buf.ctypes.data) == 0)
            for k, (n, lst) in enumerate(want):
                sp = lib.neoh5_H5Rget_region(d.id, 1, buf.ctypes.data + k * size)
                good = lib.neoh5_H5Sget_select_npoints(sp) == n
                if lst is not None:
                    got = np.zeros(lst.shape, "u8")
                    call = lib.neoh5_H5Sget_select_elem_pointlist if k == 0 else lib.neoh5_H5Sget_select_hyper_blocklist
                    good = good and call(sp, 0, len(lst), got.ctypes.data) == 0 and sorted(map(tuple, got.reshape(len(lst), -1))) == sorted(
                        map(tuple, np.asarray(lst).reshape(len(lst), -1)))
                ok(good, "%s: selection %d of %d elements" % (ver, k, n))
                lib.nh5_close(sp)
            lib.nh5_close(t)


# ------------------------------------------------------------------------------------------
def sizes():
    print("== large and growing things")
    p = path("grown.h5")
    a = rng.integers(0, 2**31, 600000)
    with neoh5.File(p, "w") as f:       # written and read in one go, as the file grows
        for k in range(3):
            f["x%d" % k] = a + k
            ok(all(np.array_equal(f["x%d" % j][()], a + j) for j in range(k + 1)), "%d datasets of 5 MB" % (k + 1))
        f["x0"].resize(a.shape)
    attempt("read by libhdf5", lambda: same(p))
    for ver in ("earliest", "latest"):  # object headers that go on in further blocks
        p = path("header_%s.h5" % ver)
        with h5py.File(p, "w", libver=ver) as h:
            h["x"] = np.arange(3)
            h.create_group("g")
        want = {}
        for turn in range(3):
            with neoh5.File(p, "r+") as f:
                for k in range(12):
                    want["a%d_%d" % (turn, k)] = v = rng.random(k * 3)
                    f["x"].attrs["a%d_%d" % (turn, k)] = v
                    f["g"].attrs["a%d_%d" % (turn, k)] = v
                    f["g/n%d_%d" % (turn, k)] = k
        with h5py.File(p, "r") as h:
            ok(all(set(h[o].attrs) == set(want) and all(np.array_equal(h[o].attrs[k], want[k]) for k in want) for o in "xg")
               and len(h["g"]) == 36 and h["g/n1_5"][()] == 5, "%s: 36 attributes and links in three turns" % ver)


def mappings():
    print("== virtual datasets: what is refused, and prefixes")
    p = path("maps.h5")
    with neoh5.File(p, "w") as f:
        f["a"] = np.arange(6)
        f["b"] = np.arange(12).reshape(3, 4)
        every = (slice(None),)

        def make(shape, src, **kw):
            return lambda: f.create_virtual("v%d" % rng.integers(1 << 30), shape, "i8", src, **kw)
        refused("an unlimited part shown in a limited one", make((6,), [((slice(0, 6),), ".", "a", (None,), every)]), "unlimited")
        refused("another number of elements", make((6,), [((slice(0, 5),), ".", "a", (6,), every)]), "")
        refused("outside the virtual dataset", make((6,), [((slice(3, 9),), ".", "a", (6,), every)]), "")
        refused("growing without a number or an unlimited source", make((6,), [(every, ".", "a", (6,), every)], maxshape=(None,)), "%b")
        d = f.create_virtual("other rank", (6,), "i8", [((slice(0, 6),), ".", "b", (6,), (slice(0, 6),))])
        refused("a source of another rank", lambda: d[()], "rank")
        d = f.create_virtual("smaller", (9,), "i8", [(None, ".", "a", (9,), None)])
        refused("all of a source that has another size", lambda: d[()], "size")
        d = f.create_virtual("shared names", (12,), "i8", [((slice(0, 6),), "far.h5", "a", (6,), every), ((slice(6, 12),), "far.h5", "a", (6,), every)])
        ok(np.array_equal(d[()], [0] * 12), "a missing file shows the fill value")
    os.makedirs(path("sub"), exist_ok=True)
    with h5py.File(path("sub/far.h5"), "w") as h:
        h["a"] = np.arange(6) + 1
    for prefix in ("${ORIGIN}/sub", path("sub")):
        os.environ["HDF5_VDS_PREFIX"] = prefix
        with neoh5.File(p) as f:
            attempt("found with the prefix %s" % ("${ORIGIN}/sub" if prefix[0] == "$" else "of a folder"),
                    lambda: list(f["shared names"][()]) == [1, 2, 3, 4, 5, 6] * 2)
        del os.environ["HDF5_VDS_PREFIX"]
    q = path("maps_h5.h5")
    with h5py.File(q, "w", libver=("v200", "latest") if h5py.version.hdf5_version_tuple[0] >= 2 else "latest") as h:
        h["a source with a long name"] = np.arange(20)
        lay = h5py.VirtualLayout((20,), "i8")
        for k in range(10):             # newer versions store a repeated name once
            lay[2 * k:2 * k + 2] = h5py.VirtualSource(".", "a source with a long name", (20,))[18 - 2 * k:20 - 2 * k]
        h.create_virtual_dataset("v", lay)
    attempt("names stored once", lambda: same(q))


old_forms()
halves()
sizes()
mappings()
limits()
packed_records()
chunks()
selections()
print("\n%d failure(s)" % len(fails))
sys.exit(1 if fails else 0)
