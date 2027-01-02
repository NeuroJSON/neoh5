#!/usr/bin/env python3
"""Random partial writes, reads, new extents, flushes and reopens of chunked datasets, compared with
NumPy arrays that get the same changes, and with what libhdf5 reads; the same again in a JData document
(.pmat), read from a copy of the file. The memory for decoded chunks is small in most rounds, so chunks
leave it and come back. usage: test_cache.py workdir [seeds [first]]"""
import os
import shutil
import sys
import numpy as np
import h5py

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bindings", "python"))
import neoh5  # noqa: E402

work = sys.argv[1] if len(sys.argv) > 1 else "/tmp/neoh5_cache"
first = int(sys.argv[3]) if len(sys.argv) > 3 else 0
seeds = range(first, first + int(sys.argv[2])) if len(sys.argv) > 2 else range(40)
os.makedirs(work, exist_ok=True)
fails = 0


def part(rng, shape):
    """a random box, sometimes with steps, or one row"""
    if rng.random() < 0.3:
        return (slice(int(rng.integers(shape[0])), None, int(shape[0]) + 1),) + tuple(slice(None) for _ in shape[1:])
    s = []
    for n in shape:
        a = int(rng.integers(n))
        s.append(slice(a, int(rng.integers(a + 1, n + 1)), int(rng.choice([1, 1, 1, 2, 3]))))
    return tuple(s)


class Other:
    """a file, read without what this process has of it in memory"""

    def __init__(self, path):
        self.copy = None
        if path.endswith(".h5"):
            self.f = h5py.File(path, "r")
        else:
            self.copy = path + ".copy"
            shutil.copyfile(path, self.copy)
            self.f = neoh5.File(self.copy, "r")

    def __enter__(self):
        return self.f

    def __exit__(self, *_):
        self.f.close()
        if self.copy:
            os.remove(self.copy)


def one(seed, ext):
    rng = np.random.default_rng(seed)
    path = os.path.join(work, "c%d.%s" % (seed, ext))
    neoh5.lib.nh5_set_cache(int(rng.choice([0, 3000, 20000, 64 << 20])))
    sets = {}
    f = neoh5.File(path, "w")
    for k in range(int(rng.integers(1, 4))):
        rank = int(rng.integers(1, 4))
        top = {1: 400, 2: 60, 3: 18}[rank]
        shape = tuple(int(x) for x in rng.integers(1, top, rank))
        chunk = tuple(int(x) for x in rng.integers(1, top // 2, rank))
        dt = rng.choice(["f8", "i4", "i2", "u1", ">f4"])
        opt = [{}, {"compression": 4}, {"compression": 1, "shuffle": True}, {"fletcher32": True}][int(rng.integers(4))]
        fill = int(rng.choice([0, 0, 7]))
        grows = rng.random() < 0.7
        f.create_dataset("d%d" % k, shape=shape, dtype=dt, chunks=tuple(min(c, n) if not grows else c for c, n in zip(chunk, shape)),
                         maxshape=(None,) * rank if grows else None, fillvalue=fill, **opt)
        sets["d%d" % k] = [np.full(shape, fill, dt), grows, fill, top]
    for step in range(60):
        name = str(rng.choice(list(sets)))
        a, grows, fill, top = sets[name]
        what = rng.random()
        if what < 0.5:
            s = part(rng, a.shape)
            v = rng.integers(0, 100, a[s].shape).astype(a.dtype)
            f[name][s] = v
            a[s] = v
        elif what < 0.75:
            s = part(rng, a.shape)
            if not np.array_equal(f[name][s], a[s]):
                return "step %d: reading %s%s" % (step, name, s)
        elif what < 0.9 and grows:
            new = tuple(int(x) for x in rng.integers(1, top, a.ndim))
            b = np.full(new, fill, a.dtype)
            both = tuple(slice(0, min(m, n)) for m, n in zip(new, a.shape))
            b[both] = a[both]
            f[name].resize(new)
            sets[name][0] = b
        elif what < 0.95:
            f.flush()
            with Other(path) as h:                   # a flushed file is complete
                for n, e in sets.items():
                    if not np.array_equal(h[n][...], e[0]):
                        return "step %d: %s after a flush" % (step, n)
        else:
            f.close()
            f = neoh5.File(path, "r+")
    f.close()
    with Other(path) as h, neoh5.File(path, "r") as g:
        for n, e in sets.items():
            if not np.array_equal(h[n][...], e[0]) or not np.array_equal(g[n][...], e[0]):
                return "%s at the end" % n
    os.remove(path)
    return ""


for seed in seeds:
    for ext in ("h5", "pmat"):
        try:
            r = one(seed, ext)
        except Exception as e:  # noqa: BLE001
            r = "%s: %s" % (type(e).__name__, e)
        if r:
            fails += 1
            print("  seed %d %s FAIL: %s" % (seed, ext, r))
neoh5.lib.nh5_set_cache(64 << 20)

# large arrays are written through a map of the file
x = np.arange(1_500_000, dtype="f8").reshape(1500, 1000)
for ext in ("h5", "pmat"):
    path = os.path.join(work, "large." + ext)
    with neoh5.File(path, "w") as f:
        f.create_dataset("plain", data=x)
        f.create_dataset("swapped", data=x.astype(">f8"))
        f.create_dataset("chunks", data=x, chunks=(70, 90))
        d = f.create_dataset("rows", shape=(0, 1000), dtype="f8", chunks=(40, 1000), maxshape=(None, 1000))
        for k in range(0, 1500, 7):
            d.resize((min(k + 7, 1500), 1000))
            d[k:k + 7] = x[k:k + 7]
    size = os.path.getsize(path)
    with Other(path) as h, neoh5.File(path, "r") as g:
        for n in ("plain", "swapped", "chunks", "rows"):
            if not np.array_equal(h[n][...], x) or not np.array_equal(g[n][...], x):
                fails += 1
                print("  %s FAIL" % n)
    if size > 4 * x.nbytes * 1.06:
        fails += 1
        print("  FAIL: the file has %d bytes" % size)
print("chunk memory: %d failures" % fails)
sys.exit(1 if fails else 0)
