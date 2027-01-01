#!/usr/bin/env python3
"""Features beyond the basic corpus, each checked against h5py (libhdf5) in both
directions. usage: test_features.py workdir"""
import os
import shutil
import subprocess
import sys
import numpy as np
import h5py

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bindings", "python"))
import neoh5  # noqa: E402

work = sys.argv[1] if len(sys.argv) > 1 else "neoh5_features"
os.makedirs(work, exist_ok=True)
fails = []
rng = np.random.default_rng(11)


def ok(cond, what):
    print("  %-66s %s" % (what, "ok" if cond else "FAIL"))
    if not cond:
        fails.append(what)


def attempt(what, fn):
    """fn() must return true; an exception is a failure, not the end of the run"""
    try:
        ok(bool(fn()), what)
    except Exception as e:
        ok(False, "%s [%s: %s]" % (what, type(e).__name__, str(e)[:120]))


def refused(what, fn, words):
    """fn() must fail with a message that contains words"""
    try:
        fn()
        ok(False, what + " [no error]")
    except Exception as e:
        ok(words in str(e), what + ("" if words in str(e) else " [%s]" % str(e)[:120]))


def path(name):
    return os.path.join(work, name)


def h5dump_ok(p, *opts):
    if not shutil.which("h5dump"):
        return True
    env = {k: v for k, v in os.environ.items() if k != "LD_PRELOAD"}      # not a sanitizer's run time
    r = subprocess.run(["h5dump", *opts, p], capture_output=True, timeout=60, env=env)
    if r.returncode:
        print(r.stderr.decode()[:1500])
    return r.returncode == 0


def attributes():
    print("== attributes larger than 64 KB")
    big, big2 = rng.random(100000), rng.random(9000)
    p = path("attr_new.h5")
    with neoh5.File(p, "w") as f:
        f["x"] = np.arange(5)
        f["x"].attrs["small"] = 1
        f["x"].attrs["big"] = big
        f["x"].attrs["text"] = "abc"
        f["x"].attrs["big2"] = big2
        f.attrs["rootbig"] = big2

    def same(o, **want):
        def plain(v):           # NeoH5 gives strings as bytes
            return v.decode() if isinstance(v, bytes) else v
        return sorted(o.attrs.keys()) == sorted(want) and all(np.array_equal(plain(o.attrs[k]), v) for k, v in want.items())

    def check(q, tag, **want):
        with h5py.File(q, "r") as h:
            attempt(tag + ": read by libhdf5", lambda: same(h["x"], **want) and list(h["x"][()]) == [0, 1, 2, 3, 4])
        with neoh5.File(q) as f:
            attempt(tag + ": read by NeoH5", lambda: same(f["x"], **want) and list(f["x"][()]) == [0, 1, 2, 3, 4])
        ok(h5dump_ok(q, "-H"), tag + ": h5dump")

    want = dict(small=1, big=big, text="abc", big2=big2)
    check(p, "new file", **want)
    with h5py.File(p, "r") as h:
        attempt("on the root group", lambda: np.array_equal(h.attrs["rootbig"], big2))
    with h5py.File(p, "r+") as h:       # libhdf5 goes on from the storage NeoH5 wrote
        for i in range(30):
            h["x"].attrs["more%02d" % i] = i
            want["more%02d" % i] = i
        h["x"].attrs["big3"] = big[:20000]
        want["big3"] = big[:20000]
        del h["x"].attrs["big2"]
        del want["big2"]
    check(p, "libhdf5 adds and deletes", **want)
    with neoh5.File(p, "r+") as f:
        f["x"].attrs["big"] = big[::-1]
        f["x"].attrs["z"] = 5
        del f["x"].attrs["more03"]
    want.update(big=big[::-1], z=5)
    del want["more03"]
    check(p, "NeoH5 edits that again", **want)
    with neoh5.File(p, "r+") as f:
        del f["x"].attrs["big"]
        del f["x"].attrs["big3"]
    del want["big"], want["big3"]
    check(p, "back to small attributes", **want)

    for n in (5000, 8000, 8190, 9000, 100000):      # around the 64 KB limit of a header message
        for edit in ("add", "delete"):
            q = path("attr_%d_%s.h5" % (n, edit))
            with h5py.File(q, "w", libver="latest") as h:
                h["x"] = np.arange(5)
                h["x"].attrs["b"] = big[:n]
                h["x"].attrs["s"] = 1
            with neoh5.File(q, "r+") as f:
                if edit == "add":
                    f["x"].attrs["c"] = 2
                else:
                    del f["x"].attrs["s"]
            check(q, "%s beside a %d byte attribute" % (edit, 8 * n),
                  **(dict(b=big[:n], s=1, c=2) if edit == "add" else dict(b=big[:n])))

    q = path("attr_grow.h5")
    with neoh5.File(q, "w") as f:
        f["x"] = np.arange(5)
        f["x"].attrs["b"] = big
        for i in range(20):
            f["x"].attrs["b"] = big + i
            f.flush()
    ok(os.path.getsize(q) < 3 * big.nbytes, "rewriting a large attribute reuses its space")
    q = path("attr_old.h5")
    with h5py.File(q, "w", libver="earliest") as h:
        h["x"] = np.arange(5)
    with neoh5.File(q, "r+") as f:
        refused("refused in an object of the old format", lambda: f["x"].attrs.__setitem__("b", big), "too large")
    with h5py.File(q, "r") as h:
        ok(list(h["x"][()]) == [0, 1, 2, 3, 4], "which stays readable")


def filters():
    print("== filters")
    from h5py import h5d, h5p, h5s, h5t, h5z
    noise = rng.integers(-2**31, 2**31 - 1, 5000).astype("i4")

    def lowlevel(h, name, ftype, data, setup, chunk=None, fill=None, mtype=None):
        pl = h5p.create(h5p.DATASET_CREATE)
        pl.set_chunk(chunk or tuple(max(1, n // 3) for n in data.shape))
        setup(pl)
        if fill is not None:
            pl.set_fill_value(np.array(fill))
        d = h5d.create(h.id, name.encode(), ftype, h5s.create_simple(data.shape), pl)
        d.write(h5s.ALL, h5s.ALL, data, mtype=mtype)

    q = path("filter_unknown.h5")       # h5py's own wheels have no SZIP
    if h5z.filter_avail(h5z.FILTER_SZIP):
        with h5py.File(q, "w") as h:
            lowlevel(h, "x", h5t.STD_I32LE, np.arange(5000, dtype="i4"), lambda pl: pl.set_szip(h5z.SZIP_NN_OPTION_MASK, 16), (500,))
        with neoh5.File(q) as f:
            refused("a filter that isn't there is an error", lambda: f["x"][()], "filter 4 (szip) is not available")

    def bits(size, prec, off=0, sign=True, be=False):
        t = {(4, True): h5t.STD_I32LE, (4, False): h5t.STD_U32LE, (2, True): h5t.STD_I16LE, (8, True): h5t.STD_I64LE,
             (2, False): h5t.STD_U16LE}[size, sign].copy()
        t.set_precision(prec)
        t.set_offset(off)
        if be:
            t.set_order(h5t.ORDER_BE)
        return t

    ints = {"i1": np.arange(-60, 60, dtype="i1"), "u1": np.arange(200, dtype="u1"), "i2": rng.integers(-300, 90, 700).astype("i2"),
            "u2": rng.integers(65000, 65536, 700).astype("u2"), "i4": rng.integers(-9, 9, (40, 30)).astype("i4"), "i4noise": noise,
            "u4": rng.integers(2**31, 2**31 + 99, 500).astype("u4"), "i8": -2**62 + rng.integers(0, 1000, 500),
            "i8ends": np.array([-2**63, 2**63 - 1, 0, 5, -1]), "u8": np.arange(2**64 - 300, 2**64 - 1, dtype="u8"),
            "const": np.full(100, -4, "i4"), "zero": np.zeros(100, "i2")}
    reals = {"f4": rng.standard_normal(900).astype("f4") * 100, "f8": rng.standard_normal((50, 20)) * 1e4,
             "f8huge": np.array([1e300, -1e300, 1, 0]), "f8const": np.full(50, 2.5)}
    small = {"small4": np.arange(-1500, 1500, dtype="i4") % 1000 - 500}
    # ---- libhdf5 writes, NeoH5 reads
    q = path("filter_h5.h5")
    with h5py.File(q, "w") as h:
        for k, a in ints.items():
            for be in (0, 1):
                b = a.astype(a.dtype.newbyteorder(">")) if be else a
                h.create_dataset("so/%s_%d" % (k, be), data=b, chunks=tuple(max(1, n // 3) for n in a.shape), scaleoffset=0)
                h.create_dataset("lzf/%s_%d" % (k, be), data=b, chunks=tuple(max(1, n // 3) for n in a.shape), compression="lzf",
                                 shuffle=bool(be))
        h.create_dataset("so/fill", data=ints["i4"], chunks=(9, 9), scaleoffset=0, fillvalue=3)
        h.create_dataset("so/fillbe", data=ints["i4"].astype(">i4"), chunks=(9, 9), scaleoffset=0, fillvalue=-3)
        h.create_dataset("so/lossy", data=ints["i2"], chunks=(90,), scaleoffset=5)
        h.create_dataset("so/gz", data=ints["i4"], chunks=(9, 9), scaleoffset=0, compression="gzip", shuffle=True)
        for k, a in reals.items():
            for dig in (0, 2, 5):
                h.create_dataset("so/%s_%d" % (k, dig), data=a, chunks=tuple(max(1, n // 3) for n in a.shape), scaleoffset=dig)
        a = small["small4"]
        nb = h["so"].create_group("nb")
        for size, prec, off, sign, be in [(4, 20, 0, True, False), (4, 20, 0, True, True), (4, 21, 7, True, False), (4, 21, 7, True, True),
                                          (4, 32, 0, True, False), (2, 11, 3, True, False), (8, 40, 9, True, True), (4, 19, 4, False, False)]:
            t = bits(size, prec, off, sign, be)
            nm = "n%d_%d_%d_%d%d" % (size, prec, off, sign, be)
            for flt in (0, 1):
                lowlevel(nb, nm + "_%d" % flt, t, a if sign else np.abs(a), (lambda pl: pl.set_filter(h5z.FILTER_NBIT, h5z.FLAG_OPTIONAL)) if flt else (lambda pl: None))
        c = h5t.create(h5t.COMPOUND, 16)
        c.insert(b"a", 0, bits(4, 18, 3))
        c.insert(b"b", 4, h5t.IEEE_F32BE)
        c.insert(b"v", 8, h5t.array_create(bits(2, 9, 0, False), (3,)))
        m = np.dtype({"names": ["a", "b", "v"], "formats": ["i4", "f4", ("i4", 3)]})
        x = np.zeros(200, m)
        x["a"], x["b"], x["v"] = np.arange(200) - 100, np.linspace(-1, 1, 200), rng.integers(0, 511, (200, 3))
        lowlevel(nb, "record", c, x, lambda pl: pl.set_filter(h5z.FILTER_NBIT, h5z.FLAG_OPTIONAL))

    def compare(q, tag):
        bad = []
        with h5py.File(q, "r") as h, neoh5.File(q) as f:
            names = []
            h.visititems(lambda n, o: names.append(n) if isinstance(o, h5py.Dataset) else None)
            for n in names:
                try:
                    a, b = h[n][()], f[n][()]
                    good = all(np.array_equal(a[k], b[k]) for k in a.dtype.names) if a.dtype.names else np.array_equal(
                        a, b, equal_nan=a.dtype.kind == "f")
                    if not good:
                        bad.append(n)
                except Exception as e:
                    bad.append("%s: %s" % (n, str(e)[:80]))
        ok(len(names) > 0 and not bad, "%s (%d datasets)%s" % (tag, len(names), " " + "; ".join(bad[:6]) if bad else ""))

    compare(q, "N-bit, scale-offset and LZF chunks of libhdf5")
    # ---- NeoH5 writes, libhdf5 reads
    q = path("filter_neo.h5")
    want = {}
    with neoh5.File(q, "w") as f:
        def put(name, a, **kw):
            want[name] = a
            return f.create_dataset(name, data=a, chunks=tuple(max(1, n // 3) for n in a.shape), **kw)
        for k, a in ints.items():
            put("so/" + k, a, scaleoffset=0)
            put("lzf/" + k, a, compression="lzf")
            put("nbit/" + k, a, nbit=True)
        put("so/fill", ints["i4"], scaleoffset=0, fillvalue=3)
        put("so/gz", ints["i4"], scaleoffset=0, compression=5, shuffle=True, fletcher32=True)
        put("lzf/shuffle", np.arange(9000, dtype="i4"), compression="lzf", shuffle=True, fletcher32=True)
        put("lzf/zeros", np.zeros((300, 400)), compression="lzf")
        put("lzf/text", np.frombuffer(b"the quick brown fox jumps over the lazy dog. " * 500, "u1"), compression="lzf")
        for k, a in reals.items():
            for dig in (0, 3):
                put("so/%s_%d" % (k, dig), a, scaleoffset=dig)
        put("so/nan", np.array([1, np.nan, 2, np.inf]), scaleoffset=2)
        refused("scale-offset of strings is refused", lambda: put("so/str", np.array([b"ab", b"c"]), scaleoffset=0), "works on integers")
        want.pop("so/str")
    compare(q, "the same written by NeoH5, read by both")
    with h5py.File(q, "r") as h:
        bad = []
        for n, a in want.items():
            tol = 0
            if n[:4] == "so/f" and a.dtype.kind == "f":
                tol = 10.0 ** -int(n[-1]) * 0.51 + np.abs(a).max() * (4e-7 if a.dtype == "f4" else 1e-15)
            b = h[n][()]
            if not (np.array_equal(a, b, equal_nan=a.dtype.kind == "f") or (tol and np.abs(a - b).max() <= tol)):
                bad.append(n)
        ok(not bad, "the values come back" + (" " + " ".join(bad) if bad else ""))
        small_enough = h["so/i4"].id.get_storage_size() < ints["i4"].nbytes / 3 and h["lzf/text"].id.get_storage_size() < 2500
        ok(small_enough, "the data is stored packed")
    ok(h5dump_ok(q, "-g", "/so") and h5dump_ok(q, "-g", "/nbit"), "h5dump reads them")
    # ---- NeoH5 changes libhdf5's chunks
    q = path("filter_h5.h5")
    with neoh5.File(q, "r+") as f:
        f["so/i4_0"][3:7, 5:9] = 8
        f["so/i4_1"][3:7, 5:9] = -8
        f["lzf/i4_0"][3:7, 5:9] = 8
        f["so/nb/n4_21_7_11_1"][10:20] = -400
        f["so/nb/n4_21_7_11_1"][20:22] = 9999999        # clamped to 21 bits
    with h5py.File(q, "r") as h:
        a = ints["i4"].copy()
        a[3:7, 5:9] = 8
        ok(np.array_equal(h["so/i4_0"][()], a) and np.array_equal(h["lzf/i4_0"][()], a), "libhdf5 reads changed chunks")
        a[3:7, 5:9] = -8
        ok(np.array_equal(h["so/i4_1"][()], a), "of big-endian integers too")
        a = small["small4"].copy()
        a[10:20] = -400
        a[20:22] = 2**20 - 1
        ok(np.array_equal(h["so/nb/n4_21_7_11_1"][()], a), "of 21-bit integers too")
    # ---- damaged chunks end in an error or in wrong values, never in a crash
    raw = open(path("filter_neo.h5"), "rb").read()
    q = path("filter_bad.h5")
    done = 0
    for k in range(120):
        b = bytearray(raw)
        for _ in range(12):
            b[rng.integers(2000, len(b))] = rng.integers(0, 256)
        open(q, "wb").write(b)
        try:
            with neoh5.File(q) as f:
                for g in ("so", "lzf", "nbit"):
                    for n in f[g].keys():
                        try:
                            f[g + "/" + n][()]
                        except neoh5.NeoH5Error:
                            pass
        except (neoh5.NeoH5Error, UnicodeError):
            pass
        done += 1
    ok(done == 120, "damaged files are survived")


def links():
    print("== external links")
    os.makedirs(path("sub"), exist_ok=True)
    main, one, two = path("link_main.h5"), path("sub/link_one.h5"), path("sub/link_two.h5")
    with h5py.File(two, "w") as h:
        h["deep"] = np.arange(4)
        h["back"] = h5py.ExternalLink("link_one.h5", "/loop")
    with h5py.File(one, "w") as h:
        h["g/d"] = np.arange(12).reshape(3, 4)
        h["g/d"].attrs["unit"] = 7
        h["g/here"] = h5py.SoftLink("d")
        h["t"] = np.dtype([("a", "i4"), ("b", "f4")])
        h["next"] = h5py.ExternalLink("link_two.h5", "deep")
        h["loop"] = h5py.ExternalLink("link_two.h5", "back")
    with neoh5.File(main, "w") as f:
        f["local"] = np.arange(3)
        for k, (file, obj) in dict(d=("sub/link_one.h5", "/g/d"), g=("sub/link_one.h5", "g"), root=("sub/link_one.h5", "/"),
                                   two=("sub/link_one.h5", "next"), loop=("sub/link_one.h5", "loop"), nofile=("nothere.h5", "/x"),
                                   noobj=("sub/link_one.h5", "/nope"), t=("sub/link_one.h5", "t"),
                                   self=("link_main.h5", "/local"), moved=("/not/there/link_moved.h5", "/m")).items():
            neoh5._ck(neoh5.lib.nh5_extlink(f.id, k.encode(), file.encode(), obj.encode()))
        neoh5._ck(neoh5.lib.nh5_softlink(f.id, b"a", b"b"))
        neoh5._ck(neoh5.lib.nh5_softlink(f.id, b"b", b"a"))
        neoh5._ck(neoh5.lib.nh5_softlink(f.id, b"via", b"/g/here"))
    with h5py.File(path("link_moved.h5"), "w") as h:
        h["m"] = 5
    with h5py.File(main, "r") as h:
        ok(all(np.array_equal(h[k][()], np.arange(12).reshape(3, 4)) for k in ("d", "g/d", "root/g/here", "via"))
           and list(h["two"][()]) == [0, 1, 2, 3], "libhdf5 follows the links NeoH5 writes")
    with neoh5.File(main) as f:
        for k in ("d", "g/d", "g/here", "root/g/d", "via"):
            attempt("follow " + k, lambda: np.array_equal(f[k][()], np.arange(12).reshape(3, 4)) and f[k].attrs["unit"] == 7)
        attempt("a link to a link", lambda: list(f["two"][()]) == [0, 1, 2, 3])
        attempt("a link into the same file", lambda: list(f["self"][()]) == [0, 1, 2])
        attempt("a file that moved next to this one", lambda: f["moved"][()] == 5)
        attempt("groups and types", lambda: sorted(f["g"].keys()) == ["d", "here"] and f["t"].dtype.names == ("a", "b"))
        refused("a missing file", lambda: f["nofile"], "cannot find the file 'nothere.h5'")
        refused("a missing object", lambda: f["noobj"], "doesn't exist")
        refused("a loop through two files", lambda: f["loop"], "too many")
        refused("a loop of soft links", lambda: f["a"], "too many")
        ok("d" in f and "nofile" not in f, "existence tests")
        d = f["d"]
    ok(d[1, 1] == 5, "an object stays readable after the file with the link is closed")
    d.close()
    with neoh5.File(main, "r+") as f:
        f["d"][0, 0] = 99
        f["d"].attrs["unit"] = 8
        f.create_dataset("g/new", data=np.arange(2))
        f["root"].create_group("made")
    with h5py.File(one, "r") as h:
        ok(h["g/d"][0, 0] == 99 and h["g/d"].attrs["unit"] == 8 and list(h["g/new"][()]) == [0, 1] and "made" in h,
           "changes through a link reach the other file")
    with h5py.File(main, "r") as h:
        ok(sorted(h.keys()) == sorted(["local", "d", "g", "root", "two", "loop", "nofile", "noobj", "t", "self", "moved", "a", "b", "via"]),
           "and leave this one as it was")
    os.rename(two, path("link_two.h5"))
    os.environ["HDF5_EXT_PREFIX"] = "/nowhere" + os.pathsep + os.path.abspath(work)
    with neoh5.File(main) as f:
        attempt("HDF5_EXT_PREFIX", lambda: list(f["two"][()]) == [0, 1, 2, 3])
    del os.environ["HDF5_EXT_PREFIX"]


def numbers():
    print("== complex numbers, long double, HDF5 2.0 chunk indexes")
    z = (rng.normal(size=(5, 7)) + 1j * rng.normal(size=(5, 7))).astype("c16")
    p = path("complex_new.h5")
    with neoh5.File(p, "w") as f:
        f.create_dataset("z", data=z, native_complex=True, chunks=(2, 3), compression=4, fillvalue=1 + 2j)
        f.create_dataset("z4", data=z.astype("c8"), native_complex=True)
        f["pair"] = z
        f["z"][1, :] = 3 - 4j
    want = z.copy()
    want[1, :] = 3 - 4j
    with neoh5.File(p) as f:
        ok(f["z"][()].dtype == np.dtype("c16") and np.array_equal(f["z"][()], want), "complex: read back")
        ok(np.array_equal(f["z4"][()], z.astype("c8")) and f["pair"][()].dtype.names == ("r", "i"), "complex: single; a record stays one")
        ok(f["z"][2, 3] == want[2, 3] and np.array_equal(f["z"][1:4, ::2], want[1:4, ::2]), "complex: parts")
    if not hasattr(h5py.h5t, "COMPLEX_IEEE_F64LE"):
        print("  (this h5py has no complex datatype: comparison skipped)")
        return longdouble()
    with h5py.File(p, "r") as h:
        def raw(name, dt):
            a = np.empty(h[name].shape, dt)
            h[name].id.read(h5py.h5s.ALL, h5py.h5s.ALL, a, h[name].id.get_type())
            return a
        ok(h["z"].id.get_type().get_class() == 11 and np.array_equal(raw("z", "c16"), want) and np.array_equal(raw("z4", "c8"), z.astype("c8")),
           "complex: read by libhdf5")
    q = path("complex_h5.h5")
    with h5py.File(q, "w", libver="latest") as h:
        for name, t, dt in (("le", h5py.h5t.COMPLEX_IEEE_F64LE, "<c16"), ("be", h5py.h5t.COMPLEX_IEEE_F32BE, ">c8")):
            d = h5py.h5d.create(h.id, name.encode(), t, h5py.h5s.create_simple(z.shape))
            d.write(h5py.h5s.ALL, h5py.h5s.ALL, z.astype(dt), t)
        rec = h5py.h5t.create(h5py.h5t.COMPOUND, 24)
        rec.insert(b"n", 0, h5py.h5t.STD_I64LE)
        rec.insert(b"z", 8, h5py.h5t.COMPLEX_IEEE_F64LE)
        d = h5py.h5d.create(h.id, b"rec", rec, h5py.h5s.create_simple((3,)))
        a = np.array([(1, 1j), (2, 2 + 2j), (3, 3)], dtype=[("n", "i8"), ("z", "c16")])
        d.write(h5py.h5s.ALL, h5py.h5s.ALL, a, rec)
    with neoh5.File(q) as f:
        ok(np.array_equal(f["le"][()], z) and np.array_equal(f["be"][()], z.astype("c8")), "complex: both byte orders written by libhdf5")
        ok(np.array_equal(f["rec"][()]["z"], a["z"]) and list(f["rec"][()]["n"]) == [1, 2, 3], "complex: in a record")
    longdouble()


def longdouble():
    v = np.array([1.5, -2.25, 1 / 3, 1e300, 0, np.inf, -np.inf], dtype=np.longdouble)
    if v.itemsize > 8:
        with h5py.File(path("ld_h5.h5"), "w") as h:
            h["v"] = v
            h["be"] = v.astype(v.dtype.newbyteorder(">"))
        with neoh5.File(path("ld_h5.h5")) as f:
            ok(np.array_equal(f["v"][()], v.astype("f8")) and np.array_equal(f["be"][()], v.astype("f8")), "long double: written by libhdf5")
        with neoh5.File(path("ld_new.h5"), "w") as f:
            f["v"] = v.astype("f8")
            f.create_dataset("w", shape=v.shape, dtype=np.longdouble)[...] = v.astype("f8")
        with h5py.File(path("ld_new.h5"), "r") as h:
            ok(h["w"].dtype.itemsize == v.itemsize and np.array_equal(h["w"][()], v.astype("f8")), "long double: read by libhdf5")
    p = path("index_latest.h5")
    x = np.arange(60 * 50).reshape(60, 50)
    kinds = dict(single=((60, 50), None), fixed=((7, 9), None), extensible=((7, 9), (None, 50)), btree=((7, 9), (None, None)))
    with h5py.File(p, "w", libver="latest") as h:
        for k, (c, m) in kinds.items():
            h.create_dataset(k, data=x, chunks=c, maxshape=m, compression="gzip", shuffle=True)
    with neoh5.File(p) as f:
        ok(all(np.array_equal(f[k][()], x) for k in kinds), "filtered chunks in every index of the newest format")


def virtual():
    print("== virtual datasets")
    UNL = h5py.h5s.UNLIMITED
    os.makedirs(path("vds"), exist_ok=True)

    def vp(name):
        return path("vds/" + name)

    def both(q, name, what, dtype=None):
        with h5py.File(q, "r") as h, neoh5.File(q) as f:
            a, b = h[name][()], f[name][()]
        ok(a.shape == b.shape and np.array_equal(a, b), what + ("" if a.shape == b.shape else " %s %s" % (a.shape, b.shape)))

    src = {}
    for i in range(4):
        src[i] = rng.integers(0, 1000, (6, 8, 10)).astype("i4") + 10000 * (i + 1)
        with h5py.File(vp("s%d.h5" % i), "w") as h:
            h.create_dataset("d", data=src[i], chunks=(2, 5, 4), compression="gzip") if i % 2 else h.create_dataset("d", data=src[i])
            h["e"] = src[i][0]

    # many mappings of random kinds, then random reads
    def rslab(n, k):        # k of n positions as (start, stride, count, block)
        for _ in range(50):
            b = int(rng.choice([v for v in range(1, k + 1) if k % v == 0]))
            c = k // b
            s = b + int(rng.integers(0, 3))
            span = (c - 1) * s + b
            if span <= n:
                return int(rng.integers(0, n - span + 1)), s, c, b
        return 0, k, 1, k

    for libver in ("earliest", "latest"):
        q, bad = vp("rand_%s.h5" % libver), 0
        with h5py.File(q, "w", libver=libver) as h:
            for t in range(12):
                shape = (24, 9, 11)
                dcpl = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
                dcpl.set_fill_value(np.array(-7, "i4"))
                for i in range(4):
                    n = [int(rng.integers(1, 5)), int(rng.integers(1, 8)), int(rng.integers(1, 10))]
                    d = [rslab(m, k) for m, k in zip((6, 9, 11), n)]
                    d[0] = (d[0][0] + 6 * i,) + d[0][1:]
                    s = [rslab(m, k) for m, k in zip((6, 8, 10), n)]
                    vs, ss = h5py.h5s.create_simple(shape), h5py.h5s.create_simple((6, 8, 10))
                    vs.select_hyperslab(*[tuple(x[j] for x in d) for j in (0, 2, 1, 3)])
                    ss.select_hyperslab(*[tuple(x[j] for x in s) for j in (0, 2, 1, 3)])
                    if t % 4 == 3 and i == 1:                          # not a regular pattern
                        vs.select_hyperslab((23, 8, 10), (1, 1, 1), op=h5py.h5s.SELECT_OR)
                        ss.select_hyperslab((5, 7, 9), (1, 1, 1), op=h5py.h5s.SELECT_OR)
                        if vs.get_select_npoints() != ss.get_select_npoints():
                            continue
                    dcpl.set_virtual(vs, b"s%d.h5" % i, b"d", ss)
                h5py.h5d.create(h.id, b"v%d" % t, h5py.h5t.NATIVE_INT32, h5py.h5s.create_simple(shape), dcpl)
        with h5py.File(q, "r") as h, neoh5.File(q) as f:
            for t in range(12):
                a, d = h["v%d" % t][()], f["v%d" % t]
                bad += not np.array_equal(a, d[()])
                for _ in range(12):
                    k = tuple(slice(int(rng.integers(0, n)), n, int(rng.integers(1, 4))) if rng.random() < .7 else int(rng.integers(0, n))
                              for n in a.shape)
                    bad += not np.array_equal(a[k], d[k])
                d.close()
        ok(bad == 0, "random mappings, whole and in part (%s)" % libver)

    # unlimited selections: with the source's extent, and with the number of sources
    q = vp("grow.h5")
    with h5py.File(vp("g.h5"), "w") as h:
        h.create_dataset("d", data=np.arange(35).reshape(7, 5), maxshape=(None, 5), chunks=(2, 5))
        h.create_dataset("w", data=np.arange(40).reshape(5, 8), maxshape=(5, None), chunks=(5, 3))
    for i in (0, 1, 2, 4):
        with h5py.File(vp("n%d.h5" % i), "w") as h:
            h["d"] = np.full((2, 5), i)
            h["100%b"] = np.full((2, 5), i)

    def growing(h, name, vsel, ssel, sdims, file, dset, fixed=False):
        dcpl = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
        dcpl.set_fill_value(np.array(-1, "i8"))
        vs = h5py.h5s.create_simple((40, 5), (UNL, 5))
        vs.select_hyperslab(*vsel)
        ss = h5py.h5s.create_simple(sdims, tuple(UNL for _ in sdims))
        ss.select_hyperslab(*ssel)
        dcpl.set_virtual(vs, file, dset, ss)
        if fixed:
            v2, s2 = h5py.h5s.create_simple((40, 5), (UNL, 5)), h5py.h5s.create_simple((2, 5))
            v2.select_hyperslab((25, 0), (2, 5))
            dcpl.set_virtual(v2, b"n1.h5", b"d", s2)
        h5py.h5d.create(h.id, name, h5py.h5t.NATIVE_INT64, h5py.h5s.create_simple((40, 5), (UNL, 5)), dcpl)
    with h5py.File(q, "w", libver="latest") as h:
        growing(h, b"plain", ((0, 0), (UNL, 1), (1, 1), (1, 5)), ((0, 0), (UNL, 1), (1, 1), (1, 5)), (7, 5), b"g.h5", b"d")
        growing(h, b"stride", ((1, 0), (UNL, 1), (5, 1), (2, 5)), ((0, 0), (UNL, 1), (3, 1), (2, 5)), (7, 5), b"g.h5", b"d")
        growing(h, b"sparse", ((1, 0), (UNL, 1), (3, 1), (1, 5)), ((0, 0), (UNL, 1), (2, 1), (1, 5)), (7, 5), b"g.h5", b"d")
        growing(h, b"part", ((1, 0), (UNL, 1), (5, 1), (3, 5)), ((0, 0), (UNL, 1), (1, 1), (1, 5)), (7, 5), b"g.h5", b"d")
        growing(h, b"both", ((0, 0), (UNL, 1), (1, 1), (1, 5)), ((0, 0), (UNL, 1), (1, 1), (1, 5)), (7, 5), b"g.h5", b"d", True)
        growing(h, b"nosource", ((0, 0), (UNL, 1), (1, 1), (1, 5)), ((0, 0), (UNL, 1), (1, 1), (1, 5)), (7, 5), b"nothere.h5", b"d")
        growing(h, b"files", ((0, 0), (UNL, 1), (3, 1), (2, 5)), ((0, 0), (1, 1), (1, 1), (2, 5)), (2, 5), b"n%b.h5", b"d")
        growing(h, b"percent", ((0, 0), (UNL, 1), (2, 1), (2, 5)), ((0, 0), (1, 1), (1, 1), (2, 5)), (2, 5), b"n%b.h5", b"100%%b")
    for name in ("plain", "stride", "sparse", "part", "both", "nosource", "files", "percent"):
        both(q, name, "unlimited: " + name)
    with neoh5.File(vp("g.h5"), "r+") as f:
        f["d"].resize((9, 5))
        f["d"][7:9, :] = 77
    both(q, "plain", "unlimited: after the source has grown")
    both(q, "part", "unlimited: a part of a block")
    with h5py.File(vp("g.h5"), "r+") as h:
        h["d"].resize((3, 5))
    both(q, "stride", "unlimited: after the source has shrunk")

    # written by NeoH5
    q = vp("new.h5")
    with neoh5.File(q, "w") as f:
        f["here"] = np.arange(10)
        n = src[0].shape[0]
        f.create_virtual("stack", (4 * n, 8, 10), "i4", [((slice(i * n, i * n + n),), "s%d.h5" % i, "d", (6, 8, 10), None) for i in range(4)])
        f.create_virtual("weave", (4 * n, 8, 10), "i4", [((slice(i, None, 4),), "s%d.h5" % i, "d", (6, 8, 10), None) for i in range(4)])
        f.create_virtual("sheets", (5, 8, 10), "f8", [((i,), "s%d.h5" % i, "d", (6, 8, 10), (2,)) for i in range(4)], fillvalue=0.5)
        f.create_virtual("same", (2, 10), "i8", [((1,), ".", "here", (10,), None)])
        f.create_virtual("nested", (3, 10), "i8", [((slice(0, 2),), ".", "same", (2, 10), None)])
        f.create_virtual("grow", (1, 5), "i8", [(None, "g.h5", "d", (None, 5), None)], maxshape=(None, 5))
        f.create_virtual("count", (1, 5), "i8", [((slice(0, None), ), "n%b.h5", "d", (2, 5), (slice(0, 1),))], maxshape=(None, 5))
        f.create_virtual("missing", (3, 4), "i4", [(None, "nothere.h5", "d", (3, 4), None)], fillvalue=9)
        refused("a mapping of different sizes", lambda: f.create_virtual("bad", (3,), "i4", [(None, ".", "here", (4,), None)]), "selects 4")
        refused("a mapping outside", lambda: f.create_virtual("bad", (3,), "i4", [((slice(1, 4),), ".", "here", (3,), None)]), "outside")
        ok("bad" not in f, "nothing is left of a refused one")
    stack = np.concatenate([src[i] for i in range(4)])
    weave = np.stack([src[i] for i in range(4)], 1).reshape(stack.shape)
    with neoh5.File(q) as f:
        ok(np.array_equal(f["stack"][()], stack) and np.array_equal(f["weave"][()], weave) and np.array_equal(f["weave"][3:20:3, 2, 1:9:2], weave[3:20:3, 2, 1:9:2]),
           "new: stacked and interleaved")
        ok(f["same"][1, 3] == 3 and f["nested"][1, 4] == 4 and f["nested"][2, 4] == 0, "new: the same file, and nested")
        ok(np.all(f["missing"][()] == 9), "new: a missing source gives the fill value")
    with neoh5.File(vp("loop.h5"), "w") as f:
        f.create_virtual("loop", (3,), "i4", [(None, ".", "loop", (3,), None)])
        refused("a dataset that shows itself", lambda: f["loop"][()], "nested virtual datasets")
    for name in ("stack", "weave", "sheets", "same", "nested", "grow", "count", "missing"):
        both(q, name, "new: %s, read by libhdf5" % name)
    ok(h5dump_ok(q, "-p", "-H"), "new: h5dump")

    # writing goes to the sources
    with neoh5.File(q, "r+") as f:
        f["weave"][4:9, 1, ::3] = 5
        refused("writing where there is no source", lambda: f["sheets"].__setitem__(Ellipsis, 1), "no source")
        refused("writing to a missing source", lambda: f["missing"].__setitem__(Ellipsis, 1), "missing")
    weave[4:9, 1, ::3] = 5
    with h5py.File(q, "r") as h, h5py.File(vp("s1.h5"), "r") as g:
        ok(np.array_equal(h["weave"][()], weave) and g["d"][1, 1, 3] == 5, "writing through a virtual dataset")
    with h5py.File(vp("str.h5"), "w") as h:
        h["s"] = ["a", "bcd", "", "long text"]
    with neoh5.File(vp("strv.h5"), "w") as f:
        f.create_virtual("v", (6,), object, [((slice(1, 5),), "str.h5", "s", (4,), None)])
    with neoh5.File(vp("strv.h5")) as f:
        ok([x.decode() for x in f["v"][()]] == ["", "a", "bcd", "", "long text", ""], "strings of variable length")


def shared():
    inc, lib = "/usr/include/hdf5/serial", "/usr/lib/x86_64-linux-gnu/hdf5/serial"
    if not os.path.exists(inc) or not shutil.which("gcc"):
        return
    print("== shared object header messages")
    c = os.path.join(os.path.dirname(os.path.abspath(__file__)), "shared_messages.c")
    env = {k: v for k, v in os.environ.items() if k != "LD_PRELOAD"}
    subprocess.run(["gcc", "-I" + inc, c, "-o", path("shared"), "-L" + lib, "-lhdf5"], check=True, env=env)
    p = path("shared.h5")
    subprocess.run([path("shared"), p], check=True, env=env)

    def same():
        with h5py.File(p, "r") as h, neoh5.File(p) as f:
            return sorted(h) == sorted(f.keys()) and all(
                np.array_equal(h[k][()], f[k][()]) and sorted(h[k].attrs) == sorted(f[k].attrs)
                and all(np.array_equal(h[k].attrs[a], f[k].attrs[a]) for a in h[k].attrs) for k in h)
    attempt("read", same)
    with neoh5.File(p, "r+") as f:
        f["d1"].attrs["new"] = 3
        f["d2"].attrs["at3"] = 4
        f["fresh"] = np.arange(3)
        f["d3"][1:3, :] = f["d0"][1:3, :]
    attempt("and after changes", same)
    ok(h5dump_ok(p), "h5dump")


def extents():
    print("== shrinking and growing again")
    p = path("extent.h5")
    for kw in ({}, dict(fillvalue=-1.5), dict(compression=4, fillvalue=2)):
        res = []
        for lib in (h5py, neoh5):
            with lib.File(p, "w") as f:
                d = f.create_dataset("x", data=np.arange(130.).reshape(10, 13), chunks=(4, 5), maxshape=(None, None), **kw)
                d.resize((6, 13))
                d.resize((6, 7))
                d.resize((11, 14))
                d[10, 3] = 7
                res.append(d[()])
            with h5py.File(p, "r") as f:
                res.append(f["x"][()])
        ok(all(np.array_equal(r, res[0]) for r in res), "elements that come back have the fill value %s" % (kw or ""))


attributes()
filters()
links()
numbers()
virtual()
shared()
extents()
print("\n%d failure(s)" % len(fails))
sys.exit(1 if fails else 0)
