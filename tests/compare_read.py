#!/usr/bin/env python3
"""Read every dataset/attribute of HDF5 files with both h5py (libhdf5) and
NeoH5 and check the values agree. usage: compare_read.py file.h5 ..."""
import os
import sys
import numpy as np
import h5py

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bindings", "python"))
import neoh5  # noqa: E402

rng = np.random.default_rng(7)


def norm(v):
    """reduce a value to plain comparable python data"""
    if isinstance(v, h5py.Reference):
        return ("ref", bool(v))
    if isinstance(v, tuple) and v[:1] == ("ref",):
        return v
    if isinstance(v, (bytes, np.bytes_)):
        return bytes(v)
    if isinstance(v, str):
        return v.encode()
    if isinstance(v, np.void) and v.dtype.names:
        return tuple(norm(v[n]) for n in v.dtype.names)
    if isinstance(v, np.void):
        return bytes(v)
    if isinstance(v, np.ndarray):
        if v.dtype.names:
            return [norm(x) for x in v.ravel()] + [v.shape]
        if v.dtype.kind == "c":
            return norm(np.stack([v.real, v.imag], -1))
        if v.dtype.kind == "O":
            return [norm(x) for x in v.ravel()] + [v.shape]
        if v.dtype.kind in "SV":
            return [bytes(x) for x in v.ravel()] + [v.shape]
        if v.dtype.kind == "b":
            v = v.astype("i1")
        return ("arr", v.shape, [float(x) if x == x else "nan" for x in v.astype("f8").ravel()])
    if isinstance(v, (complex, np.complexfloating)):
        return (float(v.real), float(v.imag))
    if isinstance(v, (np.bool_, bool)):
        return float(v)
    if isinstance(v, (np.integer, np.floating, int, float)):
        return float(v) if v == v else "nan"
    if isinstance(v, (list, tuple)):
        return [norm(x) for x in v]
    return v


def fix_neo(v, ref):
    """adapt NeoH5's representation to h5py's where they legitimately differ"""
    if isinstance(ref, np.ndarray) and ref.dtype.kind == "c" and isinstance(v, np.ndarray) and v.dtype.names:
        return v["r"] + 1j * v["i"]
    if isinstance(ref, (complex, np.complexfloating)) and isinstance(v, np.void):
        return complex(v["r"], v["i"])
    if isinstance(ref, np.ndarray) and h5py.check_ref_dtype(ref.dtype) is not None:
        o = np.empty(ref.shape, dtype=object)
        for i in np.ndindex(ref.shape):
            o[i] = ("ref", True)
        return o
    return v


def same(a, b):
    na, nb = norm(a), norm(b)
    if isinstance(na, list) and isinstance(nb, list) and len(na) == len(nb):
        return all(same_n(x, y) for x, y in zip(na, nb))
    return same_n(na, nb)


def same_n(x, y):
    if isinstance(x, tuple) and len(x) == 3 and x[0] == "arr" and isinstance(y, tuple) and len(y) == 3:
        return x[1] == y[1] and x[2] == y[2]
    if isinstance(x, (list, tuple)) and isinstance(y, (list, tuple)):
        return len(x) == len(y) and all(same_n(a, b) for a, b in zip(x, y))
    if isinstance(x, tuple) and x[:1] == ("arr",) and isinstance(y, float):
        return x[2] == [y]
    return x == y


def check(path):
    bad, n = [], 0
    hf = h5py.File(path, "r")
    nf = neoh5.File(path)

    def visit(name, obj):
        nonlocal n
        if isinstance(obj, h5py.Dataset):
            n += 1
            try:
                ref = obj[()] if obj.shape is not None else None
                got = nf[name][()] if obj.shape is not None else None
                if h5py.check_ref_dtype(obj.dtype) is not None:
                    # verify object references point to the right objects
                    raw = nf[name][()]
                    for i, r in enumerate(ref.ravel()):
                        addr = h5py.h5o.get_info(hf[r].id).addr
                        if int.from_bytes(bytes(raw.ravel()[i]), "little") != addr:
                            bad.append((name, "reference address"))
                    got = fix_neo(got, ref)
                got = fix_neo(got, ref)
                if not same(ref, got):
                    bad.append((name, "value", str(ref)[:80], str(got)[:80]))
                if obj.ndim == 2 and obj.shape[0] > 2 and obj.shape[1] > 2 and obj.dtype.kind in "iuf":
                    for _ in range(5):
                        a = rng.integers(0, obj.shape[0] - 1)
                        b = rng.integers(a + 1, obj.shape[0] + 1)
                        c = rng.integers(0, obj.shape[1] - 1)
                        s = rng.integers(1, 4)
                        r1 = obj[a:b, c::s]
                        r2 = nf[name][a:b, c::s]
                        if not np.array_equal(r1, r2):
                            bad.append((name, "slice", (a, b, c, s)))
                if obj.ndim == 1 and obj.shape[0] > 10 and obj.dtype.kind in "iuf":
                    a = rng.integers(0, obj.shape[0] // 2)
                    if not np.array_equal(obj[a::3], nf[name][a::3]):
                        bad.append((name, "slice1d"))
            except Exception as e:
                bad.append((name, "exception", repr(e)[:200]))
        try:
            keys = sorted(obj.attrs.keys())
            nobj = nf[name] if name else nf
            nkeys = sorted(nobj.attrs.keys())
            if keys != nkeys:
                bad.append((name, "attr names", keys[:5], nkeys[:5]))
            for k in keys:
                n += 1
                ref = obj.attrs[k]
                got = nobj.attrs[k]
                if not same(ref, fix_neo(got, ref)):
                    bad.append((name + "@" + k, "attr value", str(ref)[:60], str(got)[:60]))
        except Exception as e:
            bad.append((name, "attr exception", repr(e)[:200]))

    visit("", hf)
    hf.visititems(visit)
    # group listings
    def lst(name, obj):
        if isinstance(obj, h5py.Group):
            hk = sorted(obj.keys())
            nk = sorted(nf[name].keys())
            if hk != nk:
                bad.append((name, "links", hk[:5], nk[:5]))
    hf.visititems(lst)
    if sorted(hf.keys()) != sorted(nf.keys()):
        bad.append(("/", "links"))
    return n, bad


if __name__ == "__main__":
    total = 0
    for p in sys.argv[1:]:
        n, bad = check(p)
        total += len(bad)
        print("%-40s %4d objects  %s" % (os.path.basename(p), n, "OK" if not bad else "%d FAILURES" % len(bad)))
        for b in bad[:40]:
            print("   ", b)
    sys.exit(1 if total else 0)
