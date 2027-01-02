#!/usr/bin/env python3
"""Reading JData documents in BJData (.pmat files): every form of docs/pmat.md, written here byte by
byte from the BJData and JData specifications. usage: test_jdata.py DIRECTORY
Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later"""
import gzip
import json
import os
import random
import struct
import sys
import zlib
import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bindings", "python"))
import neoh5

MARK = {"u1": "U", "i1": "i", "u2": "u", "i2": "I", "u4": "m", "i4": "l", "u8": "M", "i8": "L", "f2": "h", "f4": "d", "f8": "D"}
NAME = {"u1": "uint8", "i1": "int8", "u2": "uint16", "i2": "int16", "u4": "uint32", "i4": "int32", "u8": "uint64", "i8": "int64",
        "f2": "half", "f4": "single", "f8": "double"}
work = sys.argv[1]
bad = []
count = 0


class Raw(bytes):
    """BJData that is ready"""


def num(n):
    return b"l" + struct.pack("<i", n)


def text(s):
    s = s.encode() if isinstance(s, str) else s
    return num(len(s)) + s


def enc(v):
    """a value as BJData: a numpy array as a typed container, column-major when it lies so"""
    if isinstance(v, Raw):
        return bytes(v)
    if v is None:
        return b"Z"
    if isinstance(v, (bool, np.bool_)):
        return b"T" if v else b"F"
    if isinstance(v, int):
        return b"L" + struct.pack("<q", v)
    if isinstance(v, float):
        return b"D" + struct.pack("<d", v)
    if isinstance(v, str):
        return b"S" + text(v)
    if isinstance(v, np.generic):
        return MARK[v.dtype.str[1:]].encode() + v.tobytes()
    if isinstance(v, np.ndarray):
        m = b"[$" + MARK[v.dtype.str[1:]].encode() + b"#"
        col = v.ndim > 1 and not v.flags.c_contiguous
        if v.ndim == 1:
            m += num(v.size)
        else:
            m += (b"[" if col else b"") + b"[" + b"".join(num(n) for n in v.shape) + b"]" + (b"]" if col else b"")
        return m + v.tobytes("F" if col else "C")
    if isinstance(v, dict):
        return b"{" + b"".join(text(k) + enc(x) for k, x in v.items()) + b"}"
    return b"[" + b"".join(enc(x) for x in v) + b"]"


def file(name, *roots):
    p = os.path.join(work, name + ".pmat")
    with open(p, "wb") as f:
        f.write(b"".join(enc(r) for r in roots))
    return p


def check(what, good):
    global count
    count += 1
    if not good:
        bad.append(what)
        print("WRONG:", what)


def same(a, b):
    a, b = np.asarray(a), np.asarray(b)
    return a.shape == b.shape and bool(np.array_equal(a, b))


def refused(what, fn, word=""):
    try:
        fn()
    except Exception as e:
        return check(what + ": " + str(e), word in str(e))
    check(what + " was accepted", False)


def note(x, **more):
    """the start of an annotation"""
    d = {"_ArrayType_": NAME[x.dtype.str[1:]], "_ArraySize_": list(x.shape)}
    d.update(more)
    return d


def shuffled(b, n):
    return np.frombuffer(b, "u1").reshape(-1, n).T.tobytes() if n else b


def payload(b):
    return np.frombuffer(b, "u1")


def zstd(b):
    """a frame of one block stored as it is"""
    return b"\x28\xb5\x2f\xfd\xa0" + struct.pack("<I", len(b)) + struct.pack("<I", len(b) << 3 | 1)[:3] + b


def tiles(x, shape, order="C", code=zlib.compress, shuffle=0, slack=0, index=False, special=()):
    """an array in tiles, as a dict"""
    grid = [-(-n // c) for n, c in zip(x.shape, shape)]
    items = []
    for k in range(int(np.prod(grid))):
        at = np.unravel_index(k, grid, order)
        t = x[tuple(slice(i * c, (i + 1) * c) for i, c in zip(at, shape))]
        if k in special:
            items.append(special[k])
        else:
            items.append(enc(payload(code(shuffled(t.tobytes(order), shuffle)))) + b"N" * slack)
    d = note(x, _ArrayOrder_=order.lower() if order == "F" else "r", _ArrayChunks_=list(shape),
             _ArrayZipType_={zlib.compress: "zlib", gzip.compress: "GZIP", zstd: "zstd"}.get(code, "identity"), _ArrayZipSize_=[1, x.size])
    if order == "F":
        d["_ArrayOrder_"] = "col"
    if shuffle:
        d["_ArrayShuffle_"] = shuffle
    if index:
        at, off = [], 1
        for i in items:
            at.append(off)
            off += len(i)
        d["_ArrayChunkIndex_"] = np.array(at + [off], "u4") + (index - 1)
    d["_ArrayZipData_"] = Raw(b"[" + b"".join(items) + b"]")
    return d


def values():
    doc, want = {}, {}
    for t in MARK:
        doc["s_" + t] = want["s_" + t] = np.dtype(t).type(77)
        x = np.arange(24).astype(t)
        for n, v in {"v_": x, "m_": x.reshape(4, 6), "c_": np.asfortranarray(x.reshape(4, 6)), "d_": np.asfortranarray(x.reshape(2, 3, 4)), "e_": x[:0]}.items():
            doc[n + t] = want[n + t] = v
    big = np.arange(300 * 401.0).reshape(300, 401)
    doc.update(big=np.asfortranarray(big), four=np.asfortranarray(np.arange(3 * 4 * 5 * 6).reshape(3, 4, 5, 6)), flat=np.asfortranarray(big[:1]))
    want.update(big=big, four=doc["four"], flat=big[:1])
    with neoh5.File(file("values", doc)) as f:
        check("names", sorted(f.keys()) == sorted(doc))
        for k, v in want.items():
            got = f[k][...]
            check("value " + k, same(got, v) and got.dtype == v.dtype)
        check("slices of a column-major array", same(f["big"][5:290:7, 17], big[5:290:7, 17]) and same(f["four"][1:3, ::2, 3, 1:], want["four"][1:3, ::2, 3, 1:]))
        check("no chunks of their own", f["big"].chunks is None)
    table = [["MmapVersion", "0.5"], ["ReferenceFileBytes", 99], ["$", [1, 2, 3, 4]]]
    with neoh5.File(file("other", table, {"yes": True, "no": False, "none": None, "text": "h\u00e9", "empty": "", "one": Raw(b"Cx"), "chars": Raw(b"[$C#U\x03abc"),
                                          "huge": Raw(b"H" + text("12345678901234567890")), "byte": Raw(b"B\x07"),
                                          "counted": Raw(b"[#U\x02U\x05U\x06"), "opt": Raw(b"{$U#U\x02U\x01a\x08U\x01b\x09"),
                                          "c64": Raw(b"EU\x08U\x08" + struct.pack("<2f", 1, 2)), "uuid": Raw(b"EU\x0aU\x10" + bytes(range(16))),
                                          "void": Raw(b"EU\x0cU\x00"), "": 1, ".": 2, "a/b": 3, "it's.a\\b": {"x": 4}, "twice": 1, "last": 9, "twi": 0})) as f:
        check("true and false", f["yes"][...] == 1 and f["no"][...] == 0)
        check("null", f["none"].shape is None)
        check("texts", [f[k][...] for k in ("text", "empty", "one", "chars", "huge")] == [b"h\xc3\xa9", b"", b"x", b"abc", b"12345678901234567890"])
        check("byte, and counted containers", f["byte"][...] == 7 and same(f["counted"][...], [5, 6]) and f["opt/b"][...] == 9)
        check("extensions", f["c64"][...]["i"] == 2 and bytes(f["uuid"][...])[:3] == b"\0\1\2" and f["void"].shape == ())
        check("names that HDF5 does not allow", {"%", "%2E", "a%2Fb"} <= set(f.keys()) and f["it's.a\\b/x"][...] == 4)
    p = file("dup", Raw(b"{" + text("a") + enc(1) + text("b") + enc(2) + text("a") + enc(3) + b"}"))
    with neoh5.File(p) as f:
        check("the last of two members with one name", f["a"][...] == 3 and f.keys() == ["a", "b"])
    with neoh5.File(file("list", [1, "a", {"q": 2}])) as f:
        check("a document that is a list", f["data/2/q"][...] == 2 and f["data/1"][...] == b"a")
    with neoh5.File(file("array", big)) as f:
        check("a document that is an array", same(f["data"][...], big))


def lists():
    doc = {"int": [1, 2, 300], "mixed": [1, 2.5], "flags": [True, False], "deep": [[[1, 2], [3, 4], [5, 6]]], "big": [Raw(b"M" + b"\xff" * 8), 1],
           "words": ["a", Raw(b"Cb"), "", None], "none": [], "ragged": [[1, 2], [3]], "both": [1, True], "objects": [{"a": 1}, {"a": 2}],
           "vlen": [np.arange(3.0), np.arange(1.0)], "even": [np.arange(3, dtype="i2"), np.arange(3, 6, dtype="i2")], "uneven": [[1], [[2]]]}
    with neoh5.File(file("lists", doc)) as f:
        for k in ("int", "mixed", "flags", "deep"):
            check("list " + k, same(f[k][...], np.array(doc[k])))
        check("unsigned list", f["big"][0] == 2**64 - 1)
        check("list of texts", list(f["words"][...])[:3] == [b"a", b"b", b""])
        check("empty list", f["none"].shape == (0,))
        check("lists that are groups", f["ragged/1"][0] == 3 and f["both/0"][...] == 1 and f["objects/1/a"][...] == 2 and f["uneven/1"][0, 0] == 2)
        v = f["vlen"][...]
        check("arrays of several lengths", same(v[0], [0, 1, 2]) and same(v[1], [0]))
        check("arrays of one length", same(f["even"][...], [[0, 1, 2], [3, 4, 5]]))


def annotated():
    x = np.arange(70.0).reshape(10, 7)
    z = zlib.compress
    i2 = (x * 3).astype("i2")
    c = x[:4, :5] + 1j * x[3:7, :5]
    planes = np.concatenate([c.real.ravel(), c.imag.ravel()])
    cplanes = np.concatenate([c.real.ravel("F"), c.imag.ravel("F")])
    pairs = np.asfortranarray(np.stack([c.real.ravel("F"), c.imag.ravel("F")]))
    flags = x % 3 == 0
    doc = {
        "plain": note(x, _ArrayData_=x.ravel()), "col": note(x, _ArrayOrder_="column", _ArrayData_=x.ravel("F")),
        "c1": note(x, _ArrayOrder_=Raw(b"Cc"), _ArrayData_=x.ravel("F")), "self": note(x, _ArrayData_=np.asfortranarray(x)),
        "nums": note(x, _ArrayData_=[float(v) for v in x.ravel()]), "nested": note(x, _ArrayData_=x.tolist()),
        "cast": note(x, _ArrayData_=x.ravel().astype("u1")), "castcol": note(x, _ArrayOrder_="c", _ArrayData_=x.ravel("F").astype("u1")),
        "zip": note(x, _ArrayZipType_="zlib", _ArrayZipSize_=[1, 70], _ArrayZipData_=payload(z(x.tobytes()))),
        "zipcol": note(x, _ArrayOrder_="c", _ArrayZipType_="zlib", _ArrayZipSize_=[1, 70], _ArrayZipData_=payload(z(x.tobytes("F")))),
        "gzip": note(x, _ArrayShuffle_=8, _ArrayZipType_="gzip", _ArrayZipSize_=[1, 70], _ArrayZipData_=payload(gzip.compress(shuffled(x.tobytes(), 8)))),
        "zstd": note(x, _ArrayZipType_="zstd", _ArrayZipSize_=[1, 70], _ArrayZipData_=payload(zstd(x.tobytes()))),
        "two": note(x, _ArrayZipType_=["base64", "zlib"], _ArrayZipSize_=[1, 70], _ArrayZipData_=None),
        "big": note(x, _ArrayZipEndian_="big", _ArrayZipType_="identity", _ArrayZipSize_=[1, 70], _ArrayZipData_=payload(x.astype(">f8").tobytes())),
        "pieces": note(x, _ArrayChunks_=[16], _ArrayZipType_="zlib", _ArrayZipSize_=[1, 70],
                       _ArrayZipData_=[payload(z(x.ravel()[i:i + 16].tobytes())) for i in range(0, 64, 16)] + [None]),
    }
    import base64
    doc["two"]["_ArrayZipData_"] = base64.b64encode(z(x.tobytes())).decode()
    with neoh5.File(file("annotated", doc)) as f:
        for k in doc:
            want = x if k != "pieces" else np.where(np.arange(70) < 64, x.ravel(), 0).reshape(10, 7)
            check("annotated " + k, same(f[k][...], want) and same(f[k][2:9:3, 1:4], want[2:9:3, 1:4]) and f[k][...].dtype == "f8")
    size = {"_ArrayIsComplex_": True, "_ArrayType_": "double", "_ArraySize_": [4, 5]}
    doc = {
        "planes": dict(size, _ArrayData_=planes), "cplanes": dict(size, _ArrayOrder_="c", _ArrayData_=cplanes), "pairs": dict(size, _ArrayOrder_="c", _ArrayData_=pairs),
        "zip": dict(size, _ArrayZipType_="zlib", _ArrayZipSize_=[2, 20], _ArrayZipData_=payload(z(planes.tobytes()))),
        "lists": dict(size, _ArrayData_=[float(v) for v in planes]),
    }
    t = [payload(z(np.concatenate([p.real.ravel(), p.imag.ravel()]).tobytes())) for p in (c[:3, :4], c[:3, 4:], c[3:, :4], c[3:, 4:])]
    doc["tiles"] = dict(size, _ArrayChunks_=[3, 4], _ArrayZipType_="zlib", _ArrayZipSize_=[2, 20], _ArrayZipData_=t[:3] + [0.0])
    with neoh5.File(file("complex", doc)) as f:
        for k in doc:
            v = f[k][...]
            want = c.copy()
            if k == "tiles":
                want[3:, 4:] = 0
            check("complex " + k, same(v["r"] + 1j * v["i"], want))
    log = {"_ArrayType_": "logical", "_ArraySize_": [10, 7]}
    chars = np.frombuffer(b"abcdef", "u1")
    doc = {
        "flags": dict(log, _ArrayData_=flags.ravel().astype("u1")), "fcol": dict(log, _ArrayOrder_="c", _ArrayData_=np.asfortranarray(flags.astype("u1"))),
        "flist": dict(log, _ArrayData_=[bool(v) for v in flags.ravel()]),
        "line": {"_ArrayType_": "char", "_ArraySize_": [1, 6], "_ArrayData_": chars}, "str": {"_ArrayType_": "char", "_ArraySize_": [1, 6], "_ArrayData_": "abcdef"},
        "rows": {"_ArrayType_": "char", "_ArraySize_": [2, 3], "_ArrayData_": chars},
        "rcol": {"_ArrayType_": "char", "_ArraySize_": [2, 3], "_ArrayOrder_": "c", "_ArrayData_": np.frombuffer(b"adbecf", "u1")},
        "scalar": {"_ArrayType_": "int16", "_ArraySize_": 1, "_ArrayData_": [5]}, "nosize": {"_ArrayType_": "int16", "_ArraySize_": [], "_ArrayData_": [5]},
        "one": {"_ArrayType_": "int16", "_ArraySize_": [1], "_ArrayData_": 5}, "sizef": {"_ArrayType_": "int16", "_ArraySize_": np.array([1.0, 2.0]), "_ArrayData_": [5, 6]},
        "sparse": {"_ArrayType_": "double", "_ArraySize_": [9, 9], "_ArrayIsSparse_": True, "_ArrayData_": x[:3]},
        "enum": {"_DataInfo_": {"q": 1}, "_EnumKey_": ["lo", "hi"], "_EnumValue_": np.array([2, 1, 0], "u1")},
        "codes": {"_DataInfo_": {":enumCodes": np.array([-5, 70], "i4")}, "_EnumKey_": ["lo", "hi"], "_EnumValue_": np.array([2, 1, 0], "u1")},
        "codelist": {"_DataInfo_": {":enumCodes": [3, 4]}, "_EnumKey_": [1, 2.5], "_EnumValue_": [2, 1]},
        "badenum": {"_EnumKey_": ["lo", "lo"], "_EnumValue_": [1, 1]}, "noenum": {"_EnumKey_": 5, "_EnumValue_": [1, 1]}, "realenum": {"_EnumKey_": ["a"], "_EnumValue_": [1.5]},
        "only": {"_EnumValue_": [1]}, "half": {"_ArrayType_": "double", "_ArraySize_": [1, 2]}, "odd": {"_ArrayType_": "what", "_ArraySize_": [1], "_ArrayData_": [1]},
    }
    with neoh5.File(file("special", doc)) as f:
        check("logical arrays", all(same(f[k][...], flags) for k in ("flags", "fcol", "flist")))
        check("texts as arrays", f["line"][...] == b"abcdef" and f["str"][...] == b"abcdef" and list(f["rows"][...]) == [b"abc", b"def"] and list(f["rcol"][...]) == [b"abc", b"def"])
        check("scalars and one element", f["scalar"].shape == () and f["nosize"].shape == () and f["one"].shape == (1,) and f["scalar"][...] == 5 and same(f["sizef"][...], [[5, 6]]))
        check("a sparse array is a group", same(f["sparse/_ArrayData_"][...], x[:3]))
        check("enumerations", same(f["enum"][...], [2, 1, 0]) and same(f["codes"][...], [70, -5, 0]) and same(f["codelist"][...], [4, 3]) and f["enum"].attrs["q"] == 1)
        check("what is no enumeration or array", all(len(f[k].keys()) > 0 for k in ("badenum", "noenum", "realenum", "only", "half", "odd")))


def tiled():
    x = np.cumsum(np.arange(37 * 29 * 5.0)).reshape(37, 29, 5)
    doc = {}
    for order in "CF":
        for name, code in (("zlib", zlib.compress), ("gzip", gzip.compress), ("zstd", zstd), ("raw", lambda b: b)):
            doc[name + order] = tiles(x, (8, 10, 5), order, code)
        doc["shuffle" + order] = tiles(x, (8, 10, 3), order, shuffle=8)
        doc["index" + order] = tiles(x, (8, 10, 3), order, slack=30, index=1)
        doc["stale" + order] = tiles(x, (8, 10, 3), order, slack=30, index=6)
    doc["short"] = dict(tiles(x, (8, 29, 5)), _ArrayChunks_=[8, 99])
    flat = x.reshape(37, -1)
    doc["marked"] = tiles(flat, (20, 100), special={0: b"ZNN", 1: enc(7), 2: enc(flat[20:, :100].ravel()), 3: enc(0.5)})
    doc["marked"]["_DataInfo_"] = {":default": -1, ":maxDims": [float("inf"), 300], "unit": "mm"}
    with neoh5.File(file("tiled", doc)) as f:
        for k in doc:
            want = x
            if k == "marked":
                want = flat.copy()
                want[:20, :100], want[:20, 100:], want[20:, 100:] = -1, 7, 0.5
                check("largest dimensions", f[k].maxshape == (None, 300) and list(f[k].attrs.keys()) == ["unit"])
            s = tuple(slice(n // 3, n - 1) for n in want.shape)
            check("tiles " + k, same(f[k][...], want) and same(f[k][s], want[s]) and same(f[k][1], want[1]) and same(f[k][::9], want[::9]))
        check("their shape", f["zlibC"].chunks == (8, 10, 5) and f["short"].chunks == (8, 29, 5))


def records():
    s = (b"{" + text("id") + b"m" + text("pos") + b"{" + text("x") + b"D" + text("y") + b"D}" + text("val") + b"[ddd]" + text("m") + b"[[UU][UU]]"
         + text("tag") + b"SU\x04" + text("gap") + b"Z" + text("odd") + b"[UD]}")
    dt = np.dtype([("id", "<u4"), ("pos", [("x", "<f8"), ("y", "<f8")]), ("val", "<f4", (3,)), ("m", "u1", (2, 2)), ("tag", "S4"), ("odd", [("0", "u1"), ("1", "<f8")])])
    r = np.zeros(6, dt)
    r["id"], r["tag"], r["val"] = np.arange(6), [b"a", b"bb", b"ccc", b"dddd", b"", b"f"], np.arange(18).reshape(6, 3)
    r["pos"]["y"], r["m"], r["odd"]["1"] = np.arange(6) / 4, np.arange(24).reshape(6, 2, 2), 2.5
    cols = b"".join([r["id"].tobytes(), r["pos"]["x"].tobytes(), r["pos"]["y"].tobytes()] + [r["val"][:, i].tobytes() for i in range(3)]
                    + [r["m"][:, i, j].tobytes() for i in range(2) for j in range(2)] + [r["tag"].tobytes(), r["odd"]["0"].tobytes(), r["odd"]["1"].tobytes()])
    words = [b"Alice", b"", b"Bob"]
    t = b"{" + text("on") + b"T" + text("kind") + b"[$S#U\x02" + text("red") + text("green") + text("name") + b"[$l]" + text("v") + b"U}"
    tail = struct.pack("<4i", 0, 5, 5, 8) + b"".join(words)
    rows = b"".join(struct.pack("<cBiB", b"TF"[i % 2:i % 2 + 1], (1, 0, 1)[i], i, i * 3) for i in range(3))
    columns = b"TFT" + bytes([1, 0, 1]) + struct.pack("<3i", 0, 1, 2) + bytes([0, 3, 6])
    doc = {"rows": Raw(b"[$" + s + b"#" + num(6) + r.tobytes()), "cols": Raw(b"{$" + s + b"#" + num(6) + cols),
           "grid": Raw(b"[$" + s + b"#[" + num(2) + num(3) + b"]" + r.tobytes()), "gridcol": Raw(b"[$" + s + b"#[[" + num(2) + num(3) + b"]]" + r.tobytes()),
           "words": Raw(b"[$" + t + b"#U\x03" + rows + tail), "wcols": Raw(b"{$" + t + b"#U\x03" + columns + tail), "after": 1}
    with neoh5.File(file("records", doc)) as f:
        for k, want in (("rows", r), ("cols", r), ("grid", r.reshape(2, 3)), ("gridcol", r.reshape(2, 3, order="F"))):
            got = f[k][...]
            check("records " + k, got.shape == want.shape and all(got[n].tolist() == want[n].tolist() for n in dt.names))
        check("one record", f["rows"][4]["id"] == 4 and f["after"][...] == 1)
        for k in ("words", "wcols"):
            got = f[k][...]
            check("records with texts, " + k, got["on"].tolist() == [1, 0, 1] and list(got["kind"]) == [b"green", b"red", b"green"] and list(got["name"]) == words
                  and got["v"].tolist() == [0, 3, 6])


def metadata():
    x = np.arange(6.0).reshape(2, 3)
    doc = {"_DataInfo_": {"title": "root", "n": 3, "v": np.arange(4, dtype="u2"), "w": ["a", "b"], "on": True, "made": {"by": ["me", 1.5, None, False], "q": '"\n'},
                          "none": {}, ":hidden": 1, "a": {"_ArrayType_": "double", "_ArraySize_": [2, 3], "_ArrayZipType_": "zlib", "_ArrayZipSize_": [1, 6],
                                                          "_ArrayZipData_": payload(zlib.compress(x.tobytes()))},
                          "t": tiles(x, (2, 2))},
           "g": {"_DataInfo_": {"unit": "mm"}, "x": dict({"_DataInfo_": {"unit": "s", "k": 2.5}}, **note(x, _ArrayData_=x))},
           "five": {"_DataInfo_": {"unit": "kg"}, "_ArrayType_": "double", "_ArraySize_": 1, "_ArrayData_": 5.0}}
    with neoh5.File(file("meta", doc)) as f:
        a = f["/"].attrs
        check("names of attributes", list(a.keys()) == ["title", "n", "v", "w", "on", "made", "none", "a", "t"] and f.keys() == ["five", "g"])
        check("attributes", a["title"] in (b"root", "root") and a["n"] == 3 and same(a["v"], [0, 1, 2, 3]) and len(a["w"]) == 2 and same(a["a"], x) and same(a["t"], x))
        made = a["made"]
        check("structures as JSON", json.loads(made) == {"by": ["me", 1.5, None, False], "q": '"\n'})
        check("attributes further down", f["g"].attrs["unit"] in (b"mm", "mm") and f["g/x"].attrs["k"] == 2.5 and same(f["g/x"][...], x) and f["five"][...] == 5
              and f["five"].attrs["unit"] in (b"kg", "kg"))


def links():
    x = np.arange(6.0).reshape(2, 3)
    file("linked", {"far": x, "li": [{"q": 8}]})
    doc = {"a": {"x": x}, "li": [1, "b"], "soft": {"_DataLink_": "$.a.x"}, "hard": {"_DataLink_": {"URI": "$.a['x']", "LinkType": "hard"}},
           "item": {"_DataLink_": "$.li[1]"}, "out": {"_DataLink_": "linked.pmat:$.far"}, "deep": {"_DataLink_": {"URI": "linked.pmat:$.li[0].q"}},
           "file": {"_DataLink_": "linked.pmat"}, "gone": {"_DataLink_": "$.no.such"}, "nofile": {"_DataLink_": "none.pmat:$.a"}, "anchor": {"_DataLink_": "#here"},
           "many": {"_DataLink_": "$.a.*"}, "lost": {"_DataLink_": {"URI": "$.zz", "LinkType": "hard"}}, "self": {"_DataLink_": "$.self"}, "vector": {"_DataLink_": [1, 2]}}
    with neoh5.File(file("links", doc)) as f:
        check("links", all(same(f[k][...], x) for k in ("soft", "hard", "out", "file/far")) and f["item"][...] == b"b" and f["deep"][...] == 8)
        for k in ("gone", "nofile", "anchor", "many", "lost", "self"):
            check("link " + k + " leads nowhere", k in f.keys())
            refused("link " + k, lambda: f[k])
    path = os.path.join(work, "outer.h5")
    with neoh5.File(path, "w") as f:
        neoh5.lib.nh5_extlink(neoh5.C.c_int64(f.id), b"in", b"linked.pmat", b"/li/0")
    with neoh5.File(path) as f:
        check("an HDF5 file's link into a JData file", f["in/q"][...] == 8)


def replaced():
    def record(path, v):
        return {"_DataInfo_": {"_DataReplaces_": path}, "_DataRecord_": v}

    def stub(k):
        return {"_DataReplace_": "$%d" % k}
    x = np.arange(70.0).reshape(10, 7)
    t = tiles(x, (4, 4), special={1: enc(stub(3)) + b"NNN"})
    with neoh5.File(file("replaced", {"a": stub(2), "b": {"c": [1, stub(4)], "d": stub(6)}, "t": t, "m": dict(note(x), _ArrayData_=stub(5))}, record("$.old", 1),
                         record("$.a", x), record("$.t._ArrayZipData_[1]", payload(zlib.compress(x[:4, 4:].tobytes()))), record("$.b.c[1]", {"q": 2}), record("$.m._ArrayData_", x.ravel()),
                         record("$.b.d", "moved"))) as f:
        check("replaced values", same(f["a"][...], x) and same(f["t"][...], x) and f["b/c/1/q"][...] == 2 and same(f["m"][...], x) and f["b/d"][...] == b"moved")
    for name, roots, word in (("missing", [{"a": stub(1)}], "missing"), ("foreign", [{"a": stub(1)}, record("$.b", 1)], "not its own"), ("chain", [{"a": stub(1)}, record("$.a", stub(1))], "not its own"),
                              ("plain", [{"a": stub(1)}, 5], "not its own"), ("bad", [{"a": {"_DataReplace_": "x"}}], "_DataReplace_"), ("notext", [{"a": {"_DataReplace_": 1}}], "_DataReplace_")):
        p = file("stub_" + name, *roots)
        refused("stub " + name, lambda: neoh5.File(p), word)


def damaged():
    def broken(name, v, word=""):
        p = file("bad_" + name, v if isinstance(v, Raw) else {"x": v})

        def look():
            with neoh5.File(p) as f:
                f["x"][...]
        refused("damaged: " + name, look, word)
    x = np.arange(70.0).reshape(10, 7)
    z = dict(note(x), _ArrayZipType_="zlib", _ArrayZipSize_=[1, 70], _ArrayZipData_=payload(zlib.compress(x.tobytes())))
    t = tiles(x, (4, 4))
    for name, v, word in [
            ("json", Raw(b'{"a": 1}'), "not an HDF5 file"), ("jsonlist", Raw(b"[1, 2]"), "not an HDF5 file"), ("text", Raw(b"hello"), "not an HDF5 file"), ("empty", Raw(b""), "not an HDF5"),
            ("cut", Raw(b"{" + text("x") + b"D12"), "truncated"), ("marker", Raw(b"{" + text("x") + b"?}"), "marker"), ("length", Raw(b"{" + text("x") + b"Si\xff}"), "negative"),
            ("nolength", Raw(b"{" + text("x") + b"SD12345678}"), "integer"), ("nocount", Raw(b"[$U]"), "count"), ("type", Raw(b"{" + text("x") + b"[$?#U\x01a}"), "type"),
            ("count", Raw(b"{" + text("x") + b"[$D#m\xff\xff\xff\xff}"), ""), ("product", Raw(b"{" + text("x") + b"[$D#[m\xff\xff\xff\xffm\xff\xff\xff\xff]}"), "larger"),
            ("dims", Raw(b"{" + text("x") + b"[$D#[D12345678]}"), "dimensions"), ("dims2", Raw(b"{" + text("x") + b"[$D#[[[U\x01]]]a}"), "dimensions"), ("dims3", Raw(b"{" + text("x") + b"[$D#[$DU\x01]a}"), "dimensions"),
            ("deep", Raw(b"{" + text("x") + b"[" * 2000), "deep"), ("schema", Raw(b"{" + text("x") + b"[${" + text("a") + b"N}#U\x01a}"), "schema"), ("schema2", Raw(b"{" + text("x") + b"[${" + text("a") + b"Z}#U\x01a}"), ""),
            ("records", Raw(b"{" + text("x") + b"[${" + text("a") + b"D}#U\x09a}"), "truncated"), ("index", Raw(b"{" + text("x") + b"[${" + text("a") + b"[$S#U\x01" + text("q") + b"}#U\x01\x07}"), "dictionary"),
            ("offsets", Raw(b"{" + text("x") + b"[${" + text("a") + b"[$U]}#U\x02\x00\x01\x00\x03\x02ab}"), "offset"),
            ("fewer", dict(note(x), _ArrayData_=x.ravel()[:60]), "elements"), ("fewer2", dict(note(x), _ArrayData_=[1, 2]), "numbers"), ("size", dict(note(x), _ArraySize_=[-1, 2], _ArrayData_=x), "_ArraySize_"),
            ("sizes", dict(note(x), _ArraySize_="a", _ArrayData_=x), "_ArraySize_"), ("codec", dict(z, _ArrayZipType_="bz2"), "not available"), ("nocodec", dict(z, _ArrayZipType_=5), "_ArrayZipType_"),
            ("codecs", dict(z, _ArrayZipType_=[5]), "_ArrayZipType_"), ("zlib", dict(z, _ArrayZipData_=payload(b"notzlib" * 3)), "damaged"), ("zshort", dict(z, _ArrayZipData_=payload(zlib.compress(b"ab"))), "2 bytes"),
            ("zlong", dict(z, _ArrayZipData_=payload(zlib.compress(x.tobytes() * 2))), ""), ("znone", dict(z, _ArrayZipData_=None), "not bytes"), ("zwide", dict(z, _ArrayZipData_=x), "not bytes"),
            ("bits", dict(z, _ArrayShuffle_=-1), "bit-shuffled"), ("shuffle", dict(z, _ArrayShuffle_=9999), "_ArrayShuffle_"), ("chunks", dict(t, _ArrayChunks_=[4, 4, 4]), "_ArrayChunks_"),
            ("chunk0", dict(t, _ArrayChunks_=[0, 4]), "_ArrayChunks_"), ("chunkn", dict(t, _ArrayChunks_=[2, 2]), "chunks"), ("chunklist", dict(t, _ArrayZipData_=5), "list of chunks"),
            ("chunktype", dict(t, _ArrayZipData_=["a"] * 6), "not data"), ("chunktype2", dict(t, _ArrayZipData_=[x[:1].astype("f4")] * 6), "not data"), ("chunktype3", dict(t, _ArrayZipData_=[[1]] * 6), "not data"),
            ("piece0", dict(z, _ArrayChunks_=[0], _ArrayZipData_=[1]), "_ArrayChunks_"), ("piecemore", dict(z, _ArrayChunks_=[70], _ArrayZipData_=[z["_ArrayZipData_"]] * 2), "more chunks"),
            ("piecefew", dict(z, _ArrayChunks_=[35], _ArrayZipData_=[payload(zlib.compress(x[:5].tobytes()))]), "fewer chunks"), ("pieceraw", dict(z, _ArrayChunks_=[35]), "list of chunks"),
            ("ctype", dict(note(x), _ArrayType_="logical", _ArrayIsComplex_=True, _ArrayData_=x), "complex")]:
        broken(name, v, word)
    p = file("ro", {"x": 1})
    refused("writing", lambda: neoh5.File(p, "r+"), "only be read")
    check("is JData", neoh5.lib.nh5_is_jdata(p.encode()) == 1 and neoh5.lib.nh5_is_hdf5(p.encode()) == 0 and neoh5.lib.nh5_is_jdata(b"/no/such") == 0)
    # bytes changed at random: an error or other values, never a crash
    random.seed(5)
    seen = {True: 0, False: 0}

    read = [0, 0]

    def attempt(fn):
        try:
            fn()
            read[0] += 1
        except (neoh5.NeoH5Error, KeyError, UnicodeDecodeError):
            read[1] += 1

    def visit(g, k, depth):
        v = g[k]
        for n in v.attrs.keys():
            attempt(lambda: v.attrs[n])
        if isinstance(v, neoh5.Group):
            walk(v, depth + 1)
        else:
            v[...]

    def walk(g, depth=0):
        for k in g.keys() if depth < 8 else []:
            attempt(lambda: visit(g, k, depth))
    for name in ("special", "tiled", "records", "meta", "links", "replaced", "lists", "other", "annotated"):
        with open(os.path.join(work, name + ".pmat"), "rb") as f:
            whole = f.read()
        for k in range(40):
            b = bytearray(whole)
            for _ in range(random.choice((1, 1, 3))):
                i = random.randrange(min(len(b), random.choice((300, 3000, len(b)))))
                b[i] = random.choice(b"[]{}$#UiuIlmLMhdDSHETFZNC\x00\x7f\xff")
            q = os.path.join(work, "r_%s_%d.pmat" % (name, k))
            with open(q, "wb") as f:
                f.write(b)
            try:
                with neoh5.File(q) as f:
                    walk(f)
                seen[True] += 1
            except neoh5.NeoH5Error:
                seen[False] += 1
            os.remove(q)
    check("changed bytes: files %s, values %s" % (seen, read), min(list(seen.values()) + read) > 0)


def program():
    """the file that jdata_test.c reads"""
    x = np.arange(70.0).reshape(10, 7)
    file("api", {"rows": dict({"_DataInfo_": {"unit": "mm"}}, **note(x, _ArrayData_=x)), "cols": np.asfortranarray(x), "tiles": tiles(x, (4, 3), "F", shuffle=8), "text": "h\u00e9",
                 "words": ["a", "bcd"], "yes": True, "link": {"_DataLink_": "$.c.rows"}, "zip": dict(note(x), _ArrayZipType_="zlib", _ArrayZipSize_=[1, 70], _ArrayZipData_=payload(zlib.compress(x.tobytes()))),
                 "rec": Raw(b"{${" + text("id") + b"U" + text("name") + b"SU\x02}#U\x02\x01\x02abc\0"), "holes": tiles(x, (5, 7), special={0: b"Z"})})


for part in (values, lists, annotated, tiled, records, metadata, links, replaced, damaged, program):
    part()
print("%d checks, %d wrong" % (count, len(bad)))
sys.exit(1 if bad else 0)
