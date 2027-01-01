#!/usr/bin/env python3
"""Write a C program that calls every function of neoh5_hdf5.h with an identifier that does
not exist and with one of the wrong kind, and prints whether each call was refused.
Built against libhdf5 (-DUSE_HDF5) it runs each call in its own process, as some of them
end the program there.
Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later"""
import re
import sys

header, out = sys.argv[1:3]
text = re.sub(r"/\*.*?\*/", " ", open(header, encoding="utf-8").read(), flags=re.S)
calls = []
for ret, name, args in re.findall(r"NH5API\s+([\w\s*]+?)\s*\b(H5\w+)\s*\(([^;]*?)\)\s*;", text):
    args = [a.strip() for a in args.replace("\n", " ").split(",")]
    if args[-1] == "..." or not any(re.match(r"hid_t\b(?!\s*\*)", a) for a in args):
        continue            # no identifier to get wrong
    if name in ("H5Eprint2", "H5Eprint1", "H5Ewalk2", "H5Eget_auto2", "H5Eset_auto2", "H5Eclear2"):
        continue            # the error functions themselves
    use = []
    for a in args:
        if re.match(r"hid_t\b(?!\s*\*)[^\[]*$", a):
            use.append("id")
        elif re.match(r"(const\s+)?char\s*\*\s*(const\s*)?\w*$", a):
            use.append('"x"' if a.startswith("const") else "(char*)buf")
        elif "*" in a or "[" in a:
            use.append("(void*)buf")
        elif re.match(r"H5\w+_(t|func_t|func\d?_t|op\d?_t)\b", a) and re.search(r"operator|iterate|_cb|_op|func|conv", a.split()[0]):
            use.append("NULL")
        else:
            m = re.match(r"(?:const\s+)?(H5\w+_t)\b", a)
            use.append("(%s)0" % m.group(1) if m else "0")
    call = "%s(%s)" % (name, ", ".join(use))
    if ret.strip() == "void":
        continue
    test = ("%s == NULL" if "*" in ret else "%s == 0" if ret.strip() in ("hsize_t", "size_t", "unsigned") else
            "%s == HADDR_UNDEF" if ret.strip() == "haddr_t" else "(long long)%s < 0") % call
    calls.append((name, test))

with open(out, "w") as f:
    f.write('#include "h5api.h"\n#ifdef USE_HDF5\n#include <unistd.h>\n#include <sys/wait.h>\n#endif\n')
    f.write("static long long buf[1024];\n")
    for name, test in calls:
        if name in ("H5Treclaim", "H5Tcomplex_create"):     # newer than most libhdf5
            f.write("#ifndef USE_HDF5\n")
            f.write("static int t_%s(hid_t id) {\n    return %s;\n}\n#endif\n" % (name, test))
            continue
        f.write("static int t_%s(hid_t id) {\n    return %s;\n}\n" % (name, test))
    f.write("static const struct { const char* name; int (*fn)(hid_t); } all[] = {\n")
    for n, _ in calls:
        new = n in ("H5Treclaim", "H5Tcomplex_create")
        f.write(("#ifndef USE_HDF5\n" if new else "") + '    {"%s", t_%s},\n' % (n, n) + ("#endif\n" if new else ""))
    f.write("""};
static void call(size_t i, hid_t id, const char* what) {
    memset(buf, 0, sizeof(buf));
#ifdef USE_HDF5
    int st = 0;
    const pid_t p = fork();
    if (p == 0) { _exit(all[i].fn(id)); }
    waitpid(p, &st, 0);
    printf("%s %s: %s\\n", all[i].name, what, !WIFEXITED(st) ? "crashed" : WEXITSTATUS(st) ? "refused" : "accepted");
#else
    printf("%s %s: %s\\n", all[i].name, what, all[i].fn(id) ? "refused" : "accepted");
#endif
}
int main(void) {
    hsize_t n = 3;
    quiet();
    setvbuf(stdout, NULL, _IONBF, 0);
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        hid_t s = H5Screate_simple(1, &n, NULL), t = H5Tcopy(H5T_NATIVE_INT);
        call(i, 12345, "missing");
        call(i, strncmp(all[i].name, "H5S", 3) ? s : t, "wrong kind");
        H5Sclose(s);
        H5Tclose(t);
    }
    return 0;
}
""")
