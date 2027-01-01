#!/usr/bin/env python3
"""Write files with NeoH5 and validate them with h5py (libhdf5) and h5dump.
Also modifies files created by libhdf5. usage: test_write.py workdir"""
import os
import sys
import shutil
import subprocess
import numpy as np
import h5py

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bindings", "python"))
import neoh5  # noqa: E402

work = sys.argv[1] if len(sys.argv) > 1 else "/tmp/neoh5_write"
os.makedirs(work, exist_ok=True)
fails = []


def ok(cond, what):
    print("  %-60s %s" % (what, "ok" if cond else "FAIL"))
    if not cond:
        fails.append(what)


def h5dump_ok(p):
    if not shutil.which("h5dump"):
        return True
    env = {k: v for k, v in os.environ.items() if k != "LD_PRELOAD"}      # not a sanitizer's run time
    r = subprocess.run(["h5dump", "-H", p], capture_output=True, env=env)
    r2 = subprocess.run(["h5dump", p], capture_output=True, env=env)
    if r.returncode or r2.returncode:
        print(r.stderr.decode()[:2000], r2.stderr.decode()[:2000])
    return r.returncode == 0 and r2.returncode == 0


rng = np.random.default_rng(3)
p = os.path.join(work, "neo_basic.h5")
print("== create", p)
A = rng.standard_normal((30, 20))
I = rng.integers(-1000, 1000, (64, 33)).astype("i4")
with neoh5.File(p, "w") as f:
    f.create_dataset("f64", data=A)
    f.create_dataset("grp/sub/i4", data=I)
    for dt in ["i1", "u1", "i2", "u2", "i4", "u4", "i8", "u8", "f4", "f8"]:
        f.create_dataset("types/" + dt, data=(rng.standard_normal(17) * 50).astype(dt))
    f.create_dataset("scalar", data=np.float64(2.5))
    f.create_dataset("chunked", data=I, chunks=(10, 10))
    f.create_dataset("gzip", data=I, chunks=(16, 11), compression=6, shuffle=True)
    f.create_dataset("fletcher", data=I, chunks=(7, 33), compression=1, fletcher32=True)
    big = np.arange(1_500_000, dtype="f8") * 0.5
    f.create_dataset("big_gzip", data=big, chunks=(100_000,), compression=4, shuffle=True)
    d = f.create_dataset("grow", shape=(0, 5), dtype="i4", chunks=(4, 5), maxshape=(None, 5))
    for k in range(7):
        d.resize((k + 1, 5))
        d[k, :] = np.arange(5) + 10 * k
    f.create_dataset("fill", shape=(12,), dtype="f4", chunks=(5,), fillvalue=-7)
    f["fill"][2:4] = 1
    f.create_dataset("fillc", shape=(4, 4), dtype="i2", fillvalue=9)
    f.create_dataset("fixstr", data=np.array([b"abc", b"de", b""], dtype="S4"))
    f.create_dataset("vstr", data=np.array(["one", "two", "θρία", ""], dtype=object))
    cdt = np.dtype([("a", "<i4"), ("b", "<f8"), ("c", "S3"), ("d", "<u2", (2,))])
    c = np.zeros(3, dtype=cdt)
    c["a"] = [1, 2, 3]; c["b"] = [.5, 1.5, 2.5]; c["c"] = [b"x", b"yz", b"abc"]; c["d"] = [[1, 2], [3, 4], [5, 6]]
    f.create_dataset("compound", data=c)
    f.create_dataset("cplx", data=np.array([1 + 2j, 3 - 4j]))
    f.create_dataset("compact", data=np.arange(6, dtype="i2"), layout=0)
    f.attrs["title"] = "NeoH5 test"
    f.attrs["version"] = np.int32(3)
    f.attrs["vec"] = np.array([1.0, 2.0, 3.0])
    f.attrs["names"] = np.array(["a", "bb", "ccc"], dtype=object)
    f.attrs["fixed"] = np.bytes_(b"fixed!")
    f["f64"].attrs["units"] = "m/s"
    f["f64"].attrs["mat"] = np.arange(6).reshape(2, 3)
    f["grp"].attrs["note"] = "group attr"
    for i in range(40):
        f["grp"].attrs["many%02d" % i] = i
    lib = neoh5.lib
    neoh5._ck(lib.nh5_softlink(f.id, b"/link_to_i4", b"/grp/sub/i4"))
    f.create_dataset("todelete", data=[1, 2, 3])
    del f["todelete"]
    f.attrs["tmp"] = 1
    del f.attrs["tmp"]
    f.attrs["version"] = np.int32(4)        # overwrite

ok(h5dump_ok(p), "h5dump reads the file")
with h5py.File(p, "r") as h:
    ok(np.array_equal(h["f64"][()], A), "f64 contiguous")
    ok(np.array_equal(h["grp/sub/i4"][()], I), "nested groups")
    for dt in ["i1", "u1", "i2", "u2", "i4", "u4", "i8", "u8", "f4", "f8"]:
        ok(h["types/" + dt].dtype == np.dtype(dt), "dtype " + dt)
    ok(h["scalar"][()] == 2.5 and h["scalar"].shape == (), "scalar")
    ok(np.array_equal(h["chunked"][()], I) and h["chunked"].chunks == (10, 10), "chunked")
    ok(np.array_equal(h["gzip"][()], I) and h["gzip"].compression == "gzip" and h["gzip"].shuffle, "gzip+shuffle")
    ok(np.array_equal(h["fletcher"][()], I) and h["fletcher"].fletcher32, "fletcher32")
    ok(np.array_equal(h["big_gzip"][()], np.arange(1_500_000, dtype="f8") * 0.5), "big gzip (zlibmt)")
    ok(np.array_equal(h["grow"][()], np.arange(5)[None, :] + 10 * np.arange(7)[:, None]) and h["grow"].maxshape == (None, 5), "resize + append")
    ok(np.array_equal(h["fill"][()], np.array([-7, -7, 1, 1] + [-7] * 8, dtype="f4")), "chunked fill value")
    ok(np.array_equal(h["fillc"][()], np.full((4, 4), 9, "i2")), "contiguous fill value")
    ok(list(h["fixstr"][()]) == [b"abc", b"de", b""], "fixed strings")
    ok([x.decode() for x in h["vstr"][()]] == ["one", "two", "θρία", ""], "vlen strings")
    hc = h["compound"][()]
    ok(list(hc["a"]) == [1, 2, 3] and list(hc["c"]) == [b"x", b"yz", b"abc"] and hc["d"].tolist() == [[1, 2], [3, 4], [5, 6]], "compound")
    ok(np.array_equal(h["cplx"][()], [1 + 2j, 3 - 4j]), "complex numbers")
    ok(h["compact"].id.get_create_plist().get_layout() == h5py.h5d.COMPACT and list(h["compact"][()]) == list(range(6)), "compact layout")
    ok(h.attrs["title"] == "NeoH5 test" and h.attrs["version"] == 4, "root attributes / overwrite")
    ok(list(h.attrs["names"]) == ["a", "bb", "ccc"], "vlen string array attribute")
    ok(h.attrs["fixed"] == b"fixed!", "fixed string attribute")
    ok("tmp" not in h.attrs and "todelete" not in h, "deletions")
    ok(h["f64"].attrs["units"] == "m/s" and h["f64"].attrs["mat"].shape == (2, 3), "dataset attributes")
    ok(len(h["grp"].attrs) == 41, "41 attributes on one object")
    ok(np.array_equal(h["link_to_i4"][()], I), "soft link")

print("== reopen r+ and modify a NeoH5 file")
with neoh5.File(p, "r+") as f:
    f["chunked"][5:15, 3:8] = -1
    f["gzip"][0, :] = 77
    f["grow"].resize((9, 5))
    f["grow"][7:9, :] = 5
    f.create_dataset("added/later", data=np.arange(4))
    f.attrs["added"] = "yes"
with h5py.File(p, "r") as h:
    J = I.copy(); J[5:15, 3:8] = -1
    ok(np.array_equal(h["chunked"][()], J), "partial chunk overwrite")
    J = I.copy(); J[0, :] = 77
    ok(np.array_equal(h["gzip"][()], J), "compressed chunk rewrite")
    ok(h["grow"].shape == (9, 5) and (h["grow"][7:9] == 5).all(), "extend again")
    ok(list(h["added/later"][()]) == [0, 1, 2, 3] and h.attrs["added"] == "yes", "new objects")
ok(h5dump_ok(p), "h5dump after modification")

# ---- modify files written by libhdf5 (old and new formats)
for libver in ["earliest", "latest"]:
    q = os.path.join(work, "h5py_%s.h5" % libver)
    print("== modify libhdf5 file", libver)
    with h5py.File(q, "w", libver=libver, userblock_size=512 if libver == "earliest" else 0) as h:
        h["x"] = np.arange(10)
        h.create_dataset("c", data=I, chunks=(8, 8), compression="gzip")
        h.create_dataset("u", data=I, chunks=(8, 8), maxshape=(None, None))
        h.create_dataset("e", data=I, chunks=(8, 8), maxshape=(None, 33))
        g = h.create_group("g")
        for i in range(20):
            g["d%d" % i] = i
        h.attrs["a"] = 1
        for i in range(12):
            h["x"].attrs["k%d" % i] = i
    with neoh5.File(q, "r+") as f:
        f["x"][2:5] = [-1, -2, -3]
        f["c"][0:8, 0:8] = 5
        f["u"].resize((70, 40))
        f["u"][64:70, 33:40] = 3
        f["e"].resize((80, 33))
        f["e"][70:80, :] = 2
        f.create_dataset("new", data=np.ones((3, 3)))
        f["g"].create_dataset("d_new", data=[42])
        f.create_group("ng/deep")
        f.attrs["b"] = "added"
        f["x"].attrs["k_new"] = 99
        del f["g/d3"]
    ok(h5dump_ok(q), "h5dump %s after NeoH5 edits" % libver)
    with h5py.File(q, "r") as h:
        x = np.arange(10); x[2:5] = [-1, -2, -3]
        ok(np.array_equal(h["x"][()], x), "%s: in-place write" % libver)
        J = I.copy(); J[0:8, 0:8] = 5
        ok(np.array_equal(h["c"][()], J), "%s: compressed chunk replace" % libver)
        U = np.zeros((70, 40), "i8"); U[:64, :33] = I; U[64:70, 33:40] = 3
        ok(np.array_equal(h["u"][()], U), "%s: grow 2-D unlimited (bt2 -> btree)" % libver)
        E = np.zeros((80, 33), "i8"); E[:64] = I; E[70:80] = 2
        ok(np.array_equal(h["e"][()], E), "%s: grow 1-D unlimited (earray -> btree)" % libver)
        ok(h["new"].shape == (3, 3) and h["g/d_new"][0] == 42 and "ng/deep" in h, "%s: new objects" % libver)
        ok(len(h["g"]) == 20 and "d3" not in h["g"], "%s: group edits" % libver)
        ok(h.attrs["b"] == "added" and h["x"].attrs["k_new"] == 99 and len(h["x"].attrs) == 13, "%s: attributes" % libver)
    # and libhdf5 can keep writing the file NeoH5 touched
    with h5py.File(q, "r+") as h:
        h["after"] = np.arange(3)
        h["g"]["d_after"] = 1
        h.attrs["c"] = 3
    with h5py.File(q, "r") as h:
        ok(list(h["after"][()]) == [0, 1, 2] and h.attrs["c"] == 3, "%s: libhdf5 writes after NeoH5" % libver)
    with neoh5.File(q) as f:
        ok(list(f["after"][()]) == [0, 1, 2] and f["g/d_after"][()] == 1, "%s: NeoH5 reads libhdf5's later writes" % libver)

print("\n%d failure(s)" % len(fails))
sys.exit(1 if fails else 0)
