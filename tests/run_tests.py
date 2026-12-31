#!/usr/bin/env python3
"""Run the NeoH5 test-suite. Needs python3, numpy, h5py; uses libhdf5 C
headers and h5dump when available for the cross-implementation checks."""
import os
import shlex
import subprocess
import sys
import tempfile
import shutil

here = os.path.dirname(os.path.abspath(__file__))
root = os.path.dirname(here)
work = tempfile.mkdtemp(prefix="neoh5_test_")
# never let a runaway test take the machine down
try:
    import resource
    resource.setrlimit(resource.RLIMIT_AS, (8 << 30, 8 << 30))
except (ImportError, ValueError, OSError):
    pass                        # not on this system
results = []


def run(name, cmd, cwd=None, expect_same=None):
    print("==== %s" % name, flush=True)
    r = subprocess.run(cmd, cwd=cwd or root)
    ok = r.returncode == 0
    results.append((name, ok))
    return ok


corpus = os.path.join(work, "corpus")
run("generate corpus with h5py", [sys.executable, os.path.join(here, "gen_corpus.py"), corpus])
files = [os.path.join(corpus, f) for f in sorted(os.listdir(corpus)) if f.endswith(".h5") and f != "other.h5"]
run("read: NeoH5 vs h5py", [sys.executable, os.path.join(here, "compare_read.py")] + files)
run("write: NeoH5 files read by libhdf5", [sys.executable, os.path.join(here, "test_write.py"), os.path.join(work, "w")])
run("features beyond the corpus", [sys.executable, os.path.join(here, "test_features.py"), os.path.join(work, "f")])

# the same HDF5 C program built against libhdf5 and NeoH5
inc = "/usr/include/hdf5/serial"
libdir = "/usr/lib/x86_64-linux-gnu/hdf5/serial"
c = os.path.join(here, "h5compat_test.c")
cw = os.path.join(work, "c")
os.makedirs(cw)
neo = os.path.join(cw, "t_neo")
cc, cxx = shlex.split(os.environ.get("CC") or "gcc"), shlex.split(os.environ.get("CXX") or "g++")
if os.name == "nt":
    neo += ".exe"
link = shlex.split(os.environ.get("NEOH5_LINK") or "-lz -lpthread")
obj = os.path.join(cw, "neo.o")
ok = subprocess.run([*cc, "-O1", "-I" + os.path.join(root, "include"), "-c", c, "-o", obj]).returncode == 0
ok = ok and subprocess.run([*cxx, obj, os.path.join(root, "lib", "libneoh5.a"), "-o", neo, *link]).returncode == 0
have_hdf5 = os.path.exists(os.path.join(inc, "hdf5.h"))
if ok and have_hdf5:
    ref = os.path.join(cw, "t_hdf5")
    ok = subprocess.run(["gcc", "-O1", "-DUSE_HDF5", "-I" + inc, c, "-o", ref, "-L" + libdir, "-lhdf5"]).returncode == 0
    if ok:
        out = {}
        for w in ["t_hdf5", "t_neo"]:
            subprocess.run([os.path.join(cw, w), "write", w + ".h5"], cwd=cw, capture_output=True)
        for rd in ["t_hdf5", "t_neo"]:
            for src in ["t_hdf5", "t_neo"]:
                out[(rd, src)] = subprocess.run([os.path.join(cw, rd), "read", src + ".h5"], cwd=cw,
                                                capture_output=True).stdout.decode()
        base = out[("t_hdf5", "t_hdf5")]
        for k, v in out.items():
            # libhdf5 may name a multiply-linked object by either of its paths
            norm = lambda s: s.replace("/grp/records_again", "/records")
            same = norm(v) == norm(base) and "FAILED" not in v
            results.append(("C API: %s reading %s's file" % k, same))
            print("==== C API: %-7s reads %-7s file: %s" % (k[0], k[1], "ok" if same else "DIFFERENT"))
elif ok:
    subprocess.run([neo, "write", "t.h5"], cwd=cw)
    results.append(("C API (NeoH5 only)", subprocess.run([neo, "read", "t.h5"], cwd=cw).returncode == 0))
else:
    results.append(("C API build", False))

print("\n================ summary")
for n, ok in results:
    print("  %-50s %s" % (n, "PASS" if ok else "FAIL"))
shutil.rmtree(work, ignore_errors=True)
sys.exit(0 if all(ok for _, ok in results) else 1)
