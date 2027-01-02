#!/usr/bin/env python3
"""NeoH5 in WebAssembly, compared with h5py: the files of the test suite read from JavaScript, and files written
there read here. Needs Node.js 18 or later, numpy, h5py, and the files that build.sh makes.
usage: test.py [st] [mt]
Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later"""
import base64
import json
import os
import subprocess
import sys
import tempfile
import h5py
import numpy as np

here = os.path.dirname(os.path.abspath(__file__))
tests = os.path.join(here, "..", "..", "..", "tests")
node = os.environ.get("NODE") or "node"
bad = []


def decoded(x):
    return x.decode(errors="replace") if isinstance(x, bytes) else x


def same(v, j):
    """a value from h5py, and what JavaScript read"""
    if isinstance(v, h5py.Empty):
        return j is None
    a = np.asarray(v)
    if not isinstance(j, dict) or "big" in j or "num" in j:         # a single value
        if a.shape:
            return False
        j = int(j["big"]) if isinstance(j, dict) and "big" in j else float(j["num"]) if isinstance(j, dict) else j
        x = decoded(a[()])
        return bool(x == j) or (x != x and j != j)
    if "dtype" not in j:                                            # a single record
        return a.shape == () and all(same(a[n][()], j[n]) for n in a.dtype.names)
    kind, shape = j["dtype"], tuple(j["shape"])
    if kind == "record":
        return a.shape == shape and set(a.dtype.names) == set(j["fields"]) and all(same(a[n], j["fields"][n]) for n in a.dtype.names)
    if kind == "string":
        return a.shape == shape and [decoded(x) for x in a.ravel()] == j["list"]
    if kind == "list":
        return a.shape == shape and all(same(x, y) for x, y in zip(a.ravel(), j["list"]))
    raw = base64.b64decode(j["bytes"])
    if kind == "reference":
        return a.shape == shape and bool(raw) == bool(a.size)
    if kind == "opaque":
        return a.shape == shape and a.tobytes() == raw
    if kind.startswith("complex") and a.dtype.names:
        a = a[a.dtype.names[0]] + 1j * a[a.dtype.names[1]]
    b = np.frombuffer(raw, dtype="u1" if kind == "bool" else kind).reshape(shape)
    with np.errstate(all="ignore"):
        return a.shape == shape and np.array_equal(a.astype(b.dtype), b, equal_nan=b.dtype.kind in "fc")


def compare(name, all_):
    n = 0
    with h5py.File(name, "r") as f:
        for path, j in all_.items():
            try:
                o = f[path]
                if isinstance(o, h5py.Datatype):
                    continue
            except (KeyError, OSError):
                if "error" not in j:
                    bad.append("%s: %s should not open" % (name, path))
                continue
            n += 1
            if "error" in j:
                try:
                    o[()]
                except OSError:
                    continue
                bad.append("%s: %s: %s" % (name, path, j["error"]))
                continue
            if set(o.attrs) != set(j["attrs"]):
                bad.append("%s: attributes of %s: %s, not %s" % (name, path, sorted(j["attrs"]), sorted(o.attrs)))
                continue
            for k in o.attrs:
                try:
                    v = o.attrs[k]
                except (TypeError, OSError):
                    continue                # h5py cannot read this one
                if not same(v, j["attrs"][k]):
                    bad.append("%s: attribute %s of %s: %s, not %r" % (name, k, path, json.dumps(j["attrs"][k])[:200], v))
            if isinstance(o, h5py.Group):
                if sorted(o) != sorted(j["keys"]):
                    bad.append("%s: members of %s: %s, not %s" % (name, path, j["keys"], sorted(o)))
                continue
            try:
                v = o[()]
            except (TypeError, OSError):
                continue
            if not same(v, j["value"]):
                bad.append("%s: %s: %s, not %r" % (name, path, json.dumps(j["value"])[:200], v))
            want = (None, None) if o.shape is None else (list(o.shape), list(o.maxshape))
            if (j["shape"], j["maxshape"]) != want or (j["chunks"] and tuple(j["chunks"])) != o.chunks:
                bad.append("%s: %s: shape %s %s, chunks %s" % (name, path, j["shape"], j["maxshape"], j["chunks"]))
    return n


def written(d):
    """the files that run.js made"""
    with h5py.File(os.path.join(d, "js.h5"), "r") as f:
        x = np.arange(24).reshape(2, 3, 4) * 1.5
        image = ((np.arange(120000) * 7) % 1000).reshape(60, 50, 40)
        good = {
            "title": f.attrs["title"] == "a file \u03b1\u03b2", "x": np.array_equal(f["a/b/x"][()], x) and f["a/b/x"].dtype == "f8",
            "attributes": f["a/b/x"].attrs["unit"] == "mm" and f["a/b/x"].attrs["count"] == 7 and f["a/b/x"].attrs["count"].dtype == "i4",
            "image": np.array_equal(f["image"][()], image) and f["image"].compression == "gzip" and f["image"].shuffle and f["image"].dtype == "u2",
            "text": f["text"].asstr()[()] == "h\u00e9llo" and list(f["words"].asstr()) == ["a", "", "bcd"],
            "grid": f["grid"].dtype == "i2" and f["grid"][()].tolist() == [[1, 2, 3], [4, 5, 6]],
            "bool": f["yes"][()] == np.True_ and f["flags"].dtype == bool and f["flags"][()].tolist() == [True, False, True],
            "integers": f["big"][()].tolist() == [1, -2, 9007199254740993] and f["huge"][()] == 2**64 - 1,
            "complex": f["z"].dtype == "c8" and f["z"][()].tolist() == [1 + 2j, 3 + 4j], "half": f["half"].dtype == "f2" and f["half"][()].tolist() == [0.5, 2],
            "grows": f["grows"].maxshape == (None, 3) and f["grows"].fillvalue == -1 and f["grows"][:, 0].tolist() == [-1, 1, 9, 9, -1],
            "filters": f["level"].fletcher32 and f["level"].compression_opts == 9 and f["lzf"].compression == "lzf" and np.array_equal(f["lzf"][()], x.ravel()),
            "links": f["again"] == f["a/b/x"] and isinstance(f.get("soft", getlink=True), h5py.SoftLink) and f.get("far", getlink=True).filename == "other.h5"}
    with h5py.File(os.path.join(d, "copy.h5"), "r") as f:       # from the .pmat file
        good["copied from .pmat"] = (np.array_equal(f["a/b/x"][()], x) and f["a/b/x"].attrs["unit"] == "mm" and np.array_equal(f["image"][()], image)
                                     and f["flags"].dtype == bool and f["z"][()].tolist() == [1 + 2j, 3 + 4j] and f["grows"].maxshape == (None, 3))
    with h5py.File(os.path.join(d, "changed_js.h5"), "r") as f, h5py.File(os.path.join(d, "made_js.h5"), "r") as g:
        good["on the disk"] = f["a/b/x"][1, 1, 1] == -5 and g["x"][()].tolist() == [1, 2, 3]
    try:
        import jdai
        a = jdai.load(os.path.join(d, "js.pmat"))
        good["jdai reads the .pmat file"] = np.array_equal(a["image"], image) and a["text"] == "h\u00e9llo"
    except ImportError:
        pass
    bad.extend("written by JavaScript: " + k for k in good if not good[k])
    return len(good)


with tempfile.TemporaryDirectory(prefix="neoh5_wasm_") as d:
    corpus = os.path.join(d, "corpus")
    for script, out in (("gen_corpus.py", corpus), ("gen_samples.py", os.path.join(d, "samples"))):
        subprocess.run([sys.executable, os.path.join(tests, script), out], check=True, stdout=subprocess.DEVNULL)
    files = [os.path.join(p, n) for p in (corpus, os.path.join(d, "samples")) for n in sorted(os.listdir(p)) if n.endswith(".h5")]
    for variant in sys.argv[1:] or ["st", "mt"]:
        env, made = dict(os.environ, NEOH5_THREADS="1" if variant == "mt" else "0"), os.path.join(d, variant)
        os.makedirs(made)
        run = os.path.join(here, "run.js")
        jobs = [subprocess.Popen([node, run, *a], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                for a in (["api", made], ["dump", os.path.join(made, "all.json"), *files])]
        for p in jobs:
            text = p.communicate()[0].decode(errors="replace")
            print("%s %s" % (variant, text.strip()))
            if p.returncode:
                bad.append("%s: exit status %d" % (variant, p.returncode))
        if not bad:
            with open(os.path.join(made, "all.json"), encoding="utf-8") as h:
                got = json.load(h)
            n = sum(compare(name, got[name]) for name in files)
            print("%s: %d objects of %d files compared with h5py, and %d facts of the files written" % (variant, n, len(files), written(made)))
print("\n".join(bad[:40]) or "all good")
sys.exit(1 if bad else 0)
