#!/usr/bin/env python3
"""Writing JData documents (.pmat files): random changes are made to a document and to an HDF5 file at
the same time, through the same calls, with flushes and new sessions in between; whenever the files are
read again, both must hold the same objects, links, attributes and values. Each document is read from a
copy, so nothing comes from the memory of the session that wrote it. With jdai for Python installed,
that reads the documents too. usage: test_jdwrite.py DIRECTORY [SEEDS [FIRST]]
Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later"""
import ctypes as C
import os
import shutil
import sys
import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bindings", "python"))
import neoh5  # noqa: E402

try:
    import jdai
except ImportError:
    jdai = None

work = sys.argv[1]
os.makedirs(work, exist_ok=True)
first = int(sys.argv[3]) if len(sys.argv) > 3 else 0
seeds = range(first, first + int(sys.argv[2])) if len(sys.argv) > 2 else range(150)
lib = neoh5.lib
lib.nh5_hardlink.argtypes = (C.c_int64, C.c_char_p, C.c_int64)
lib.nh5_softlink.argtypes = (C.c_int64, C.c_char_p, C.c_char_p)
lib.nh5_extlink.argtypes = (C.c_int64, C.c_char_p, C.c_char_p, C.c_char_p)
PAIR = [("r", "f8"), ("i", "f8")]
REC = [("a", "f8"), ("b", "<i4"), ("s", "S3"), ("v", "<f4", (2,)), ("z", PAIR)]
REC2 = [("t", "i1"), ("ok", "?"), ("x", "f8")]


def value(rng, attr=False):
    """something of a random type and shape"""
    k = int(rng.integers(14))
    shape = tuple(int(x) for x in rng.integers(1, 6, int(rng.integers(0, 4))))
    if k < 6:
        dt = str(rng.choice(["i1", "u1", "i2", "u2", "i4", "u4", "i8", "u8", "f2", "f4", "f8", ">f8", ">i4"]))
        return (rng.random(shape) * 100).astype(dt)
    if k == 6:
        return rng.random(shape) > 0.5
    if k == 7:
        z = np.zeros(shape, PAIR)
        z["r"], z["i"] = rng.random(shape), rng.random(shape)
        return z
    if k == 8:
        return np.array(rng.choice(["abc", "de", "f"], shape), "S4")
    if k in (9, 10):
        words = np.array(["", "a", "some text", "h\u00e9llo", "x" * 300], object)
        return np.array(words[rng.integers(0, 5, shape)], dtype=object)
    if k == 11:
        r = np.zeros(shape, REC)
        r["a"], r["b"], r["s"] = rng.random(shape), rng.integers(0, 9, shape), b"xy"
        r["v"], r["z"]["i"] = rng.random(shape + (2,)), 3
        return r
    if k == 12:
        r = np.zeros(shape, REC2)
        r["ok"], r["x"] = rng.random(shape) > 0.5, rng.random(shape)
        return r
    if attr:
        return np.float64(rng.random())
    return rng.random((int(rng.integers(30, 90)), 20))


def text(v):
    """values with texts in one form"""
    v = np.asarray(v)
    if v.dtype == object:
        f = [x.decode() if isinstance(x, bytes) else x for x in v.ravel()]
        return np.array(f + [None], dtype=object)[:-1].reshape(v.shape)
    if isinstance(v, (np.ndarray, np.generic)) and v.dtype.names == ("r", "i"):    # a document has one form for both
        v = v["r"] + 1j * v["i"]
    return v


def same(u, v):
    u, v = text(u), text(v)
    t = u.dtype.newbyteorder("=")
    if u.shape != v.shape or t != v.dtype.newbyteorder("="):
        return False
    return np.array_equal(u, v) or (not t.hasobject and u.astype(t).tobytes() == v.astype(t).tobytes())     # (NaN)


def compare(p, q):
    """the document p and the HDF5 file q, object by object"""
    with neoh5.File(p, "r") as f, neoh5.File(q, "r") as h:
        todo = [("/", f["/"], h["/"])]
        while todo:
            at, x, y = todo.pop()
            if at.count("/") > 7:
                continue                            # a link to a group around it
            ax, ay = sorted(x.attrs.keys()), sorted(y.attrs.keys())
            if ax != ay:
                return "attributes of %s: %s, not %s" % (at, ax, ay)
            for k in ay:
                if not same(x.attrs[k], y.attrs[k]):
                    return "attribute %s of %s: %r, not %r" % (k, at, x.attrs[k], y.attrs[k])
            if isinstance(y, neoh5.Group):
                if sorted(x.keys()) != sorted(y.keys()):
                    return "members of %s: %s, not %s" % (at, sorted(x.keys()), sorted(y.keys()))
                for k in y.keys():
                    there = k in y
                    if there != (k in x):
                        return "%s%s leads nowhere in one file" % (at, k)
                    if there:
                        todo.append((at + k + "/", x[k], y[k]))
            else:
                if not isinstance(x, neoh5.Dataset) or not same(x[()], y[()]):
                    return "values of %s" % at
                if x.maxshape != y.maxshape or (x.chunks != y.chunks and np.asarray(x[()]).dtype.kind in "iuf"):
                    return "layout of %s: %s %s, not %s %s" % (at, x.maxshape, x.chunks, y.maxshape, y.chunks)
    return ""


def check(p, q):
    c = p + ".copy"
    shutil.copyfile(p, c)
    r = compare(c, q)
    if not r and jdai:
        jdai.load(c)
    os.remove(c)
    return r


def one(seed):
    rng = np.random.default_rng(seed)
    p, q = os.path.join(work, "w%d.pmat" % seed), os.path.join(work, "w%d.h5" % seed)
    f = [neoh5.File(p, "w"), neoh5.File(q, "w")]
    lib.nh5_set_cache(int(rng.choice([0, 3000, 64 << 20])))
    groups, sets, number = ["/"], [], 0
    log = []
    for step in range(int(rng.integers(5, 60))):
        what = rng.random()
        g = str(rng.choice(groups))
        name = str(rng.choice(["n%d", "a.b%d", "x y%d", "q'%d", "[%d]", "%d"])) % number
        path = g.rstrip("/") + "/" + name
        number += 1
        if what < 0.15:
            log.append("group " + path)
            for x in f:
                x.create_group(path)
            groups.append(path)
        elif what < 0.45:
            v = value(rng)
            opt = {}
            if v.ndim and v.dtype.kind in "iuf" and rng.random() < 0.5:
                opt["chunks"] = tuple(int(rng.integers(1, n + 1)) for n in v.shape)
                if rng.random() < 0.5:
                    opt["compression"] = 4
                if rng.random() < 0.3:
                    opt["fillvalue"] = 5
                if rng.random() < 0.4:
                    opt["maxshape"] = (None,) + v.shape[1:]
            if v.dtype == PAIR and rng.random() < 0.5:          # the complex type of HDF5 2.0
                v, opt["native_complex"] = v["r"] + 1j * v["i"], True
            log.append("dataset %s %s %s %s" % (path, v.dtype, v.shape, opt))
            for x in f:
                x.create_dataset(path, data=v, **opt)
            sets.append(path)
        elif what < 0.62:
            v, at = value(rng, True), str(rng.choice(groups + sets))
            k = str(rng.choice(["unit", "k%d" % number, "some name", "a/b"]))
            log.append("attribute %s of %s: %s %s" % (k, at, v.dtype, v.shape))
            for x in f:
                o = x[at]
                if k in o.attrs:
                    del o.attrs[k]
                o.attrs[k] = v
        elif what < 0.67:
            at = str(rng.choice(groups + sets))
            keys = f[1][at].attrs.keys()
            if keys:
                k = str(rng.choice(sorted(keys)))
                log.append("no attribute %s of %s" % (k, at))
                for x in f:
                    del x[at].attrs[k]
        elif what < 0.76 and sets:
            at = str(rng.choice(sets))
            a = np.asarray(f[1][at][()])
            if a.ndim and a.shape[0]:
                k, s = int(rng.integers(a.shape[0])), int(rng.integers(1, 4))
                log.append("part of %s" % at)
                for x in f:
                    x[at][k::s] = a[::-1][k::s]
        elif what < 0.80 and sets:
            at = str(rng.choice(sets))
            d = f[1][at]
            if d.maxshape and d.maxshape[0] is None:
                n = int(rng.integers(0, 9))
                log.append("%s grows to %d" % (at, n))
                for x in f:
                    x[at].resize((n,) + tuple(d.shape[1:]))
        elif what < 0.85 and len(groups) + len(sets) > 1:
            at = str(rng.choice((groups + sets)[1:]))
            log.append("delete " + at)
            for x in f:
                del x[at]
            groups = [s for s in groups if s != at and not s.startswith(at + "/")]
            sets = [s for s in sets if s != at and not s.startswith(at + "/")]
        elif what < 0.90 and sets:
            at = str(rng.choice(sets))
            how = int(rng.integers(3))
            log.append("link %d %s to %s" % (how, path, at))
            for x in f:
                o = x[at]
                b, c = path.encode(), at.encode()
                if (lib.nh5_hardlink(x.id, b, o.id) if how == 0 else lib.nh5_softlink(x.id, b, c) if how == 1
                        else lib.nh5_extlink(x.id, b, b"other.h5", c)) < 0:
                    return "no link: " + lib.nh5_errmsg().decode()
                o.close()
            if how == 0:
                sets.append(path)
        elif what < 0.93 and sets:                  # another name for it, and the old one goes
            at = str(rng.choice(sets))
            log.append("move %s to %s" % (at, path))
            for x in f:
                o = x[at]
                lib.nh5_hardlink(x.id, path.encode(), o.id)
                o.close()
                del x[at]
            sets[sets.index(at)] = path
        elif what < 0.97:
            log.append("flush")
            for x in f:
                x.flush()
            shutil.copyfile(q, q + ".copy")
            shutil.copyfile(p, p + ".flushed")
            r = compare(p + ".flushed", q + ".copy")
            os.remove(p + ".flushed")
            os.remove(q + ".copy")
            if r:
                return "%s\n    after a flush: %s" % ("\n    ".join(log[-25:]), r)
        else:
            log.append("close and open")
            o = d = None                            # an object in use keeps its file open
            for x in f:
                x.close()
            r = check(p, q)
            if r:
                return "%s\n    %s" % ("\n    ".join(log[-25:]), r)
            f = [neoh5.File(p, "r+"), neoh5.File(q, "r+")]
    o = d = None                                    # (and Windows does not delete an open file)
    for x in f:
        x.close()
    r = check(p, q)
    if r:
        return "%s\n    at the end: %s" % ("\n    ".join(log[-25:]), r)
    # once more, changing nothing: the file stays as it is
    with open(p, "rb") as x:
        before = x.read()
    neoh5.File(p, "r+").close()
    with open(p, "rb") as x:
        if x.read() != before:
            return "opening the file changed it"
    os.remove(p)
    os.remove(q)
    return ""


fails = 0
for seed in seeds:
    try:
        r = one(seed)
    except Exception as e:  # noqa: BLE001
        r = "%s: %s" % (type(e).__name__, e)
    if r:
        fails += 1
        print("  seed %d FAIL: %s" % (seed, r))
lib.nh5_set_cache(64 << 20)
print("written documents: %d failures" % fails)
sys.exit(1 if fails else 0)
