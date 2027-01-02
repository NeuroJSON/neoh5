#!/usr/bin/env python3
"""Run the NeoH5 test-suite. Needs python3, numpy, h5py; uses libhdf5 C
headers and h5dump when available for the cross-implementation checks.
Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later"""
import difflib
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

here = os.path.dirname(os.path.abspath(__file__))
root = os.path.dirname(here)
work = tempfile.mkdtemp(prefix="neoh5_test_")
results = []
sys.stdout.reconfigure(errors="replace")
exe = ".exe" if os.name == "nt" else ""
cc, cxx = shlex.split(os.environ.get("CC") or "gcc"), shlex.split(os.environ.get("CXX") or "g++")
link = shlex.split(os.environ.get("NEOH5_LINK") or "-lpthread")
inc, libdir = "/usr/include/hdf5/serial", "/usr/lib/x86_64-linux-gnu/hdf5/serial"
sanitize = [a for a in cxx if a.startswith("-fsanitize")]
if sanitize:                    # Python has to load the sanitizers' run time before the library
    os.environ.setdefault("ASAN_OPTIONS", "detect_leaks=0:allocator_may_return_null=1")
    os.environ.setdefault("UBSAN_OPTIONS", "halt_on_error=1:print_stacktrace=1")
    preload = ":".join(subprocess.run([a for a in cxx if a[0] != "-"] + ["-print-file-name=lib%s.so" % n], stdout=subprocess.PIPE).stdout.decode().strip()
                       for n in ("asan", "ubsan"))
else:                           # never let a runaway test take the machine down
    try:
        import resource
        resource.setrlimit(resource.RLIMIT_AS, (8 << 30, 8 << 30))
    except (ImportError, ValueError, OSError):
        pass                    # not on this system
slow = bool(sanitize) or os.name == "nt" or "--coverage" in link
have_hdf5 = os.path.exists(os.path.join(inc, "hdf5.h"))


def call(cmd, cwd=None, env=None):
    """exit status, and standard output and error together"""
    r = subprocess.run(cmd, cwd=cwd or root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    return r.returncode, r.stdout.decode(errors="replace").replace("\r\n", "\n")


def report(name, good, text=""):
    results.append((name, bool(good)))
    print("==== %s%s\n%s" % (name, "" if good else ": FAILED", text), flush=True)


def python(name, script, *args):
    rc, text = call([sys.executable, os.path.join(here, script), *args],
                    env=dict(os.environ, LD_PRELOAD=preload) if sanitize and script != "gen_corpus.py" else None)
    report(name, rc == 0, text)


def build(source, out, hdf5=False):
    """a C program built against NeoH5, or against libhdf5"""
    if hdf5:
        cmds = [["gcc", "-O1", "-DUSE_HDF5", "-I" + here, "-I" + inc, source, "-o", out, "-L" + libdir, "-lhdf5_hl", "-lhdf5"]]
    else:
        cmds = [[*cc, "-O1", "-I" + here, "-I" + os.path.join(root, "include"), "-c", source, "-o", out + ".o"],
                [*cxx, out + ".o", os.path.join(root, "lib", "libneoh5.a"), "-o", out, *link]]
    for cmd in cmds:
        rc, text = call(cmd)
        if rc:
            report("build of " + os.path.basename(source), False, text)
            return False
    return True


def folder(name):
    d = os.path.join(work, name)
    os.makedirs(d, exist_ok=True)
    return d


def read(name):
    with open(os.path.join(here, "reference", name + ".txt"), encoding="utf-8") as f:
        return f.read()


def differences(a, b):
    return "\n".join(difflib.unified_diff(a.split("\n"), b.split("\n"), "expected", "NeoH5", lineterm="", n=0))


def corpus():
    d = os.path.join(work, "corpus")
    python("generate corpus with h5py", "gen_corpus.py", d)
    files = [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.endswith(".h5") and f != "other.h5"]
    python("read: NeoH5 vs h5py", "compare_read.py", *files)
    # nh5ls lists the same objects as h5py
    ls = os.path.join(root, "bin", "nh5ls" + exe)
    import h5py
    good, text = call([ls])[0] == 1 and call([ls, os.path.join(d, "missing.h5")])[0] == 1, ""
    for f in files:
        rc, out = call([ls, f])
        names = []
        with h5py.File(f, "r") as h:
            h.visit(names.append)
        listed = {s.strip().split("  ")[0].rstrip("/").lstrip("/") for s in out.split("\n")}
        missing = [n for n in names if n not in listed]
        if rc or missing:
            good, text = False, text + "%s: exit status %d, not listed: %s\n" % (f, rc, missing[:5])
    report("nh5ls", good, text)


def compat():
    """the same HDF5 C program built against libhdf5 and NeoH5, each reading both files"""
    d = folder("c")
    src = os.path.join(here, "h5compat_test.c")
    if not build(src, os.path.join(d, "t_neo" + exe)):
        return
    if not have_hdf5:
        call([os.path.join(d, "t_neo" + exe), "write", "t.h5"], d)
        rc, text = call([os.path.join(d, "t_neo" + exe), "read", "t.h5"], d)
        return report("C API (NeoH5 only)", rc == 0, text if rc else "")
    if not build(src, os.path.join(d, "t_hdf5"), True):
        return
    out = {}
    for w in ["t_hdf5", "t_neo"]:
        call([os.path.join(d, w), "write", w + ".h5"], d)
    for rd in ["t_hdf5", "t_neo"]:
        for src in ["t_hdf5", "t_neo"]:
            # libhdf5 may name a multiply-linked object by either of its paths
            out[(rd, src)] = call([os.path.join(d, rd), "read", src + ".h5"], d)[1].replace("/grp/records_again", "/records")
    base = out[("t_hdf5", "t_hdf5")]
    for k, v in out.items():
        report("C API: %s reading %s's file" % k, v == base and "FAILED" not in v)


def api(name):
    """what each call of the HDF5 API returns, as libhdf5 1.10.7 does (tests/reference)"""
    d, src = folder("api_" + name), os.path.join(here, "h5api_%s.c" % name)
    want = read("h5api_" + name)
    neo, ref = os.path.join(d, "neo" + exe), os.path.join(d, "ref")
    if not build(src, neo):
        return
    dn, dr = folder("api_%s/n" % name), folder("api_%s/r" % name)
    rc, out = call([neo], dn)
    report("HDF5 API: " + name, rc == 0 and out == want, differences(want, out))
    survey = []
    if name == "objects":
        survey.append(("NeoH5", "NeoH5", neo, dn))
    if have_hdf5 and build(src, ref, True):
        out = call([ref], dr)[1]
        if out != want:             # another version, which may differ in details
            print("note: this libhdf5 differs from the recorded one in %d lines" %
                  sum(s[:1] == "+" for s in differences(want, out).split("\n")[2:]))
        if name == "objects":
            survey += [("NeoH5", "libhdf5", neo, dr), ("libhdf5", "NeoH5", ref, dn)]
    recorded = read("h5api_survey")
    own = None                      # what this libhdf5 says of its own file
    if name == "objects" and have_hdf5:
        shutil.copy(os.path.join(dr, "objects.h5"), os.path.join(d, "own.h5"))
        own = call([ref, os.path.join(d, "own.h5")], d)[1]
    for who, whose, program, where in survey:
        want = own if who == "libhdf5" else recorded
        f = os.path.join(d, "s_%s_%s.h5" % (who, whose))
        shutil.copy(os.path.join(where, "objects.h5"), f)
        rc, out = call([program, f], d)
        good, text = rc == 0 and out == want, differences(want, out)
        if shutil.which("h5dump"):
            rc, dump = call(["h5dump", f], d)
            good, text = good and rc == 0, text + (dump[-500:] if rc else "")
        report("%s surveys and extends %s's file" % (who, whose), good, text)


def identifiers():
    """every call with identifiers that are missing or of the wrong kind"""
    d = folder("ids")
    src = os.path.join(d, "badids.c")
    rc, text = call([sys.executable, os.path.join(here, "gen_badids.py"), os.path.join(root, "include", "neoh5_hdf5.h"), src])
    if rc:
        return report("generate identifier test", False, text)
    if build(src, os.path.join(d, "ids" + exe)):
        rc, out = call([os.path.join(d, "ids" + exe)], d)
        # what every kind of identifier allows
        fine = {"%s wrong kind" % f for f in ("H5Iget_type", "H5Iget_ref", "H5Iinc_ref", "H5Idec_ref", "H5Iis_valid")} | {"H5Iis_valid missing"}
        taken = [s for s in out.split("\n") if s.endswith("accepted") and s.split(":")[0] not in fine]
        report("HDF5 API: wrong identifiers are refused", rc == 0 and out.count("\n") > 500 and not taken,
               "" if rc == 0 and not taken else "exit status %d\n%s" % (rc, "\n".join(taken or [out[-300:]])))


def native():
    """the native C API; its files read with h5py"""
    import h5py
    import numpy as np
    d = folder("native")
    if not build(os.path.join(here, "native_test.c"), os.path.join(d, "native" + exe)):
        return
    rc, text = call([os.path.join(d, "native" + exe)], d)
    report("native C API", rc == 0, text)
    if rc:
        return
    i = np.arange(5000000, dtype=np.int64)
    with h5py.File(os.path.join(d, "parallel.h5"), "r") as h:
        want = (i * i % 1000003).astype("i4")
        report("chunks compressed by several threads, read by libhdf5", all(np.array_equal(h[k][()], want) for k in h) and len(h) == 4)
    with h5py.File(os.path.join(d, "native.h5"), "r") as h:
        v = np.arange(30) ** 2 - 50
        good = (np.array_equal(h["grid"][:6].ravel(), v) and np.all(h["grid"][6:] == -7) and h["grid"].attrs["unit"] == 2.5
                and np.array_equal(h["view"][:3].ravel(), v[15:]) and np.all(h["view"][3:] == 9)
                and h["a/d/again"] == h["a/b/c"] and h5py.check_enum_dtype(h["choices"].dtype) == {"one": 1, "two": 2}
                and h["words"].asstr()[1] == "be\u03b2ta" and h["empty"].shape is None)
    report("the native API's file, read by libhdf5", good)


def jdata():
    """JData documents (.pmat), read by the Python module and by an HDF5 program, which also copies one"""
    import h5py
    import numpy as np
    d = folder("jdata")
    python("JData files", "test_jdata.py", d)
    if not build(os.path.join(here, "jdata_test.c"), os.path.join(d, "jdata" + exe)):
        return
    rc, text = call([os.path.join(d, "jdata" + exe), "api.pmat", "copy.h5", "new.pmat", "back.h5"], d)
    report("JData files through the HDF5 API", rc == 0, text if rc else "")
    if rc:
        return
    x = np.arange(70.0).reshape(10, 7)
    with h5py.File(os.path.join(d, "copy.h5"), "r") as h:
        c = h["c"]
        good = (np.array_equal(c["rows"][()], x) and np.array_equal(c["cols"][()], x) and np.array_equal(c["tiles"][()], x)
                and c["tiles"].chunks == (4, 3) and c["tiles"].compression == "gzip" and c["rows"].attrs["unit"] == "mm"
                and c["text"].asstr()[()] == "h\u00e9" and list(c["words"].asstr()) == ["a", "bcd"] and c["yes"][()] and c["link"][1, 1] == 8
                and c["rec"]["id"].tolist() == [1, 2] and c["rec"]["name"].tolist() == [b"ab", b"c"])
    report("a JData file copied to HDF5, read by libhdf5", good)
    with h5py.File(os.path.join(d, "back.h5"), "r") as h:
        c = h["c"]
        good = (c["plain"].shape == (6, 6) and c["plain"].maxshape == (None, 6) and c["plain"].chunks == (2, 4) and c["plain"].compression is None
                and c["plain"][2].tolist() == [100, 101, 102, 103, 16, 17] and np.array_equal(c["plain"][:5], c["packed"][()])
                and c["packed"].compression == "gzip" and c["plain"].fillvalue == -3 and np.array_equal(c["tiles2"][()], x)
                and c["tiles2"].compression == "gzip" and "holes" not in c["c"] and c["c/rows"].attrs["unit"] == "mm"
                and list(c["c/words"].asstr()) == ["a", "bcd"] and c["c/rec"]["id"].tolist() == [1, 2])
    report("a JData file written through the HDF5 API, copied to HDF5, read by libhdf5", good)


def jdtypes():
    """every type a JData file can hold: the same program writes a .pmat and an .h5 file, the first is copied to
    HDF5, and libhdf5 reads both"""
    import h5py
    import numpy as np
    d = folder("jdtypes")
    if not build(os.path.join(here, "jdtypes_test.c"), os.path.join(d, "jdtypes" + exe)):
        return
    for args in (["a.h5"], ["a.pmat", "copy.h5"]):
        rc, text = call([os.path.join(d, "jdtypes" + exe)] + args, d)
        report("all types through the HDF5 API: " + args[0], rc == 0, text if rc else "")
        if rc:
            return
    wrong = []

    def same(x, y, member=False):
        if isinstance(x, h5py.Empty) or isinstance(y, h5py.Empty):
            return isinstance(x, h5py.Empty) and isinstance(y, h5py.Empty)
        x, y = np.asarray(x), np.asarray(y)
        if x.dtype.names:
            return x.dtype.names == y.dtype.names and all(same(x[n], y[n], True) for n in x.dtype.names)
        if x.shape != y.shape or x.dtype.newbyteorder("=") != y.dtype.newbyteorder("="):
            return False
        if not member and h5py.check_enum_dtype(x.dtype) != h5py.check_enum_dtype(y.dtype):
            return False                        # (records keep an enumeration's numbers only)
        return all(np.array_equal(u, v) for u, v in zip(x.ravel(), y.ravel())) if x.dtype.hasobject else np.array_equal(x, y)

    with h5py.File(os.path.join(d, "a.h5"), "r") as f, h5py.File(os.path.join(d, "copy.h5"), "r") as h:
        for name in ["/"] + list(f) + ["group"]:
            x, y = f[name], h["c" if name == "/" else "c/" + name]
            if sorted(x.attrs) != sorted(y.attrs):
                wrong.append("attributes of %s: %s, not %s" % (name, sorted(y.attrs), sorted(x.attrs)))
                continue
            wrong += ["attribute %s of %s: %r, not %r" % (k, name, y.attrs[k], x.attrs[k]) for k in x.attrs if not same(x.attrs[k], y.attrs[k])]
            if isinstance(x, h5py.Dataset):
                if not same(x[()], y[()]):
                    wrong.append("%s: %r %r, not %r %r" % (name, y.dtype, y[()], x.dtype, x[()]))
                base = x.id.get_type()                  # (the dimensions of an array type follow those of the dataset)
                more = base.get_array_dims() if isinstance(base, h5py.h5t.TypeArrayID) else ()
                if x.maxshape + more != y.maxshape if x.shape is not None else y.shape is not None:
                    wrong.append("%s grows to %s, not %s" % (name, y.maxshape, x.maxshape))
        if sorted(f) != sorted(h["c"]):
            wrong.append("members: %s" % (set(f) ^ set(h["c"])))
    report("all types in a JData file, read by libhdf5 from a copy", not wrong, "\n".join(wrong)[:4000])


def codec():
    """the compression code: its streams read with zlib and zstd, and theirs of every kind read with it"""
    import zlib
    d = folder("codec")
    source, out = os.path.join(here, "codec_test.cpp"), os.path.join(d, "codec" + exe)
    jdai = os.path.join(root, "src", "jdai")
    rc, text = call([*cxx, "-std=c++11", "-O1", "-Djdai=neoh5_jdai", "-I" + jdai, "-I" + os.path.join(jdai, "include"), source,
                     os.path.join(root, "lib", "libneoh5.a"), "-o", out, *link])
    if rc:
        return report("build of codec_test.cpp", False, text)
    text = b"".join(b"%d: %d, " % (i % 977, i * i % 10007) for i in range(60000))
    noise = b"".join(zlib.crc32(b"%d" % i).to_bytes(4, "little") for i in range(60000))
    names = []

    def put(name, raw, level, strategy, bits=15, flush=None):
        names.append(name)
        for end, wbits in (("z", bits), ("gz", bits + 16)):
            c = zlib.compressobj(level, zlib.DEFLATED, wbits, 9, strategy)
            part = flush or len(raw) + 1
            z = b"".join(c.compress(raw[i:i + part]) + (c.flush(zlib.Z_FULL_FLUSH) if flush else b"") for i in range(0, len(raw), part))
            with open(os.path.join(d, name + "." + end), "wb") as f:
                f.write(z + c.flush())
        with open(os.path.join(d, name + ".raw"), "wb") as f:
            f.write(raw)
    for k, raw in enumerate((text, noise, text[:100000] + noise[:100000] + bytes(200000), b"", b"a")):
        for level in (0, 1, 6, 9):
            put("level%d_%d" % (level, k), raw, level, zlib.Z_DEFAULT_STRATEGY)
        for strategy in (zlib.Z_FILTERED, zlib.Z_HUFFMAN_ONLY, getattr(zlib, "Z_RLE", 3), getattr(zlib, "Z_FIXED", 4)):
            put("strategy%d_%d" % (strategy, k), raw, 6, strategy)
        put("window_%d" % k, raw, 6, zlib.Z_DEFAULT_STRATEGY, 9)
        put("flushed_%d" % k, raw * 4, 6, zlib.Z_DEFAULT_STRATEGY, 15, 50000)
    zstd = shutil.which("zstd")                 # the reference program, where there is one
    for k in range(5) if zstd else []:
        raw = os.path.join(d, "level6_%d" % k)
        for level, more in ((1, []), (3, ["--no-check"]), (9, ["--check"]), (19, []), (22, ["--ultra"])):
            name = "level6_%d.%d.zst" % (k, level)
            if call([zstd, "-q", "-f", "-%d" % level, *more, raw + ".raw", "-o", os.path.join(d, name)])[0] == 0:
                names.append(name)
    rc, text = call([out, d, *names])
    made = [os.path.join(d, n) for n in sorted(os.listdir(d)) if n.startswith("zs_") and n.endswith(".zst")]
    if zstd and not rc:
        rc, text = call([zstd, "-d", "-q", "-f", *made])
        for n in made if not rc else []:
            if open(n[:-4], "rb").read() != open(n[:-4] + ".raw", "rb").read():
                rc, text = 1, text + "zstd reads %s differently\n" % n
    for n in sorted(os.listdir(d)) if not rc else []:
        if n.startswith("out_") and n.endswith(".raw"):
            base = os.path.join(d, n[:-4])
            raw, z, gz = [open(base + e, "rb").read() for e in (".raw", ".z", ".gz")]
            if zlib.decompress(z) != raw or zlib.decompress(gz, 31) != raw:
                rc, text = 1, text + "zlib reads %s differently\n" % n
    report("DEFLATE, byte shuffle and Zstandard" + ("" if zstd else " (no zstd program)"), rc == 0, text)


def damage():
    """files with changed metadata: no crash, no hang"""
    samples, d = folder("samples"), folder("damage")
    rc, text = call([sys.executable, os.path.join(here, "gen_samples.py"), samples])
    if rc:
        return report("generate samples", False, text)
    exe_ = os.path.join(d, "damage" + exe)
    if not build(os.path.join(here, "damage_test.c"), exe_):
        return
    files = sorted(os.listdir(samples))

    def one(f):
        return call([exe_, "4000" if slow else "20000", os.path.join(samples, f)], folder(os.path.join("damage", f)))
    with ThreadPoolExecutor(4) as pool:
        out = list(pool.map(one, files))
    for f, (rc, text) in zip(files, out):
        report("damaged metadata: " + f, rc == 0, text if not rc else "exit status %d\n%s" % (rc, text[-500:]))


jobs = [corpus,
        lambda: python("write: NeoH5 files read by libhdf5", "test_write.py", os.path.join(work, "w")),
        lambda: python("chunks kept in memory", "test_cache.py", os.path.join(work, "c")),
        lambda: python("JData files written and changed", "test_jdwrite.py", os.path.join(work, "jw")),
        lambda: python("features beyond the corpus", "test_features.py", os.path.join(work, "f")),
        lambda: python("old forms, damaged chunks, limits", "test_formats.py", os.path.join(work, "o")),
        compat, lambda: api("values"), lambda: api("objects"), lambda: api("convert"), identifiers, native, codec, jdata, jdtypes, damage]


def guarded(job):
    try:
        job()
    except Exception as e:
        report("%s: %s" % (type(e).__name__, e), False)


with ThreadPoolExecutor(4) as pool:
    list(pool.map(guarded, jobs))
print("\n================ summary")
for n, ok in results:
    print("  %-58s %s" % (n, "PASS" if ok else "FAIL"))
shutil.rmtree(work, ignore_errors=True)
sys.exit(0 if all(ok for _, ok in results) else 1)
