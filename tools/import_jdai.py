#!/usr/bin/env python3
"""Copy jdai's DEFLATE, Zstandard and byte-shuffle code (https://github.com/NeuroJSON/jdai) into src/jdai.

Usage: import_jdai.py JDAI_DIRECTORY COMMIT

Only the files that the filters and the JData reader need are copied, unchanged except for the
second line of their headers, which becomes the tag below, and mentions of files outside jdai. The commit is
recorded in src/jdai/JDAI_COMMIT.
Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later"""
import os
import re
import subprocess
import sys

FILES = ["include/jdai/codec.hpp", "src/bits.hpp", "src/deflate.cpp", "src/threads.cpp", "src/threads.hpp",
         "src/zstd.cpp"]
TAG = __doc__.split("\n")[-1]         # the last line above
dest = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "jdai")


def git(*args):
    return subprocess.run(["git", "-C", sys.argv[1]] + list(args), check=True, stdout=subprocess.PIPE).stdout.decode()


commit = git("rev-parse", sys.argv[2] + "^{commit}").strip()
for name in FILES:
    lines = git("show", commit + ":" + name).split("\n")
    if not lines[1].startswith("// Dual"):
        sys.exit("import_jdai: unexpected header in " + name)
    lines[1] = "// " + TAG
    text = "\n".join(lines)
    text = re.sub(r"\s*\*?\s*\(\w+/\S*\.(c|py)\)", "", text).replace("the holder's ", "").replace("docs/spec/pmat.md", "the pmat format")
    out = os.path.join(dest, name.replace("src/", ""))
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
with open(os.path.join(dest, "JDAI_COMMIT"), "w") as f:
    f.write(commit + "\n")
print("jdai %s: %d files" % (commit[:8], len(FILES)))
