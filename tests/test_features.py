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
    r = subprocess.run(["h5dump", *opts, p], capture_output=True)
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
    noise = rng.integers(-2**31, 2**31 - 1, 5000).astype("i4")
    q = path("filter_unknown.h5")
    with h5py.File(q, "w") as h:
        for name, data in (("noise", noise), ("smooth", np.arange(5000, dtype="i4"))):
            pl = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
            pl.set_chunk((500,))
            pl.set_szip(h5py.h5z.SZIP_NN_OPTION_MASK, 16)
            d = h5py.h5d.create(h.id, name.encode(), h5py.h5t.STD_I32LE, h5py.h5s.create_simple(data.shape), pl)
            d.write(h5py.h5s.ALL, h5py.h5s.ALL, data)
    with neoh5.File(q) as f:
        refused("a filter that isn't there is an error", lambda: f["smooth"][()], "filter 4 (szip) is not available")


attributes()
filters()
print("\n%d failure(s)" % len(fails))
sys.exit(1 if fails else 0)
