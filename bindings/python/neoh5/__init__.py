"""
neoh5 - Python bindings for NeoH5 (an independent HDF5 implementation)

    import neoh5
    with neoh5.File("data.h5") as f:
        x = f["/group/dataset"][...]          # numpy array
        print(f["/group"].attrs["units"])
    with neoh5.File("new.h5", "w") as f:
        f.create_dataset("a/b", data=np.arange(10), chunks=(5,), compression=4)

JData files (.pmat) are created, read and changed the same way.

Only numpy and ctypes are needed. The shared library is located from
NEOH5_LIB, next to this package, or in ../../lib relative to it.
"""
import ctypes as C
import os
import numpy as np

__all__ = ["File", "Group", "Dataset", "lib", "NeoH5Error"]


def _load():
    names = ["libneoh5.so", "libneoh5.dylib", "neoh5.dll"]
    here = os.path.dirname(os.path.abspath(__file__))
    cands = []
    if os.environ.get("NEOH5_LIB"):
        cands.append(os.environ["NEOH5_LIB"])
    for d in [here, os.path.join(here, "..", "..", "..", "lib")]:
        cands += [os.path.join(d, n) for n in names]
    for c in cands:
        if os.path.exists(c):
            return C.CDLL(c)
    raise OSError("cannot find the NeoH5 shared library; set NEOH5_LIB")


lib = _load()
H = C.c_int64
U64P = C.POINTER(C.c_uint64)


class TypeInfo(C.Structure):
    _fields_ = [("cls", C.c_int), ("size", C.c_size_t), ("is_signed", C.c_int),
                ("big_endian", C.c_int), ("is_vlen_str", C.c_int), ("utf8", C.c_int),
                ("nfields", C.c_int), ("rank", C.c_int), ("dims", C.c_uint64 * 32), ("strpad", C.c_int)]


class CreateOpts(C.Structure):
    _fields_ = [("layout", C.c_int), ("chunk", U64P), ("deflate", C.c_int),
                ("shuffle", C.c_int), ("fletcher32", C.c_int), ("fill", C.c_void_p),
                ("lzf", C.c_int), ("nbit", C.c_int), ("scaleoffset", C.c_int), ("scale", C.c_int)]


class VSource(C.Structure):
    _fields_ = [("file", C.c_char_p), ("dataset", C.c_char_p), ("start", U64P), ("count", U64P), ("stride", U64P),
                ("src_rank", C.c_int), ("src_dims", U64P), ("src_start", U64P), ("src_count", U64P), ("src_stride", U64P)]


def _sig(name, res, *args):
    f = getattr(lib, name)
    f.restype = res
    f.argtypes = list(args)


_sig("nh5_errmsg", C.c_char_p)
_sig("nh5_open", H, C.c_char_p, C.c_char_p)
_sig("nh5_flush", C.c_int, H)
_sig("nh5_close", C.c_int, H)
_sig("nh5_kind", C.c_int, H)
_sig("nh5_get", H, H, C.c_char_p)
_sig("nh5_exists", C.c_int, H, C.c_char_p)
_sig("nh5_mkgroup", H, H, C.c_char_p)
_sig("nh5_nchildren", C.c_int64, H)
_sig("nh5_child", C.c_int, H, C.c_int64, C.c_char_p, C.c_size_t, C.POINTER(C.c_int))
_sig("nh5_unlink", C.c_int, H, C.c_char_p)
_sig("nh5_softlink", C.c_int, H, C.c_char_p, C.c_char_p)
_sig("nh5_extlink", C.c_int, H, C.c_char_p, C.c_char_p, C.c_char_p)
_sig("nh5_type_int", H, C.c_int, C.c_int)
_sig("nh5_type_float", H, C.c_int)
_sig("nh5_type_string", H, C.c_size_t, C.c_int)
_sig("nh5_type_record", H, C.c_size_t)
_sig("nh5_type_add_field", C.c_int, H, C.c_char_p, C.c_size_t, H)
_sig("nh5_type_array", H, H, C.c_int, U64P)
_sig("nh5_type_list", H, H)
_sig("nh5_type_complex", H, H)
_sig("nh5_type_enum", H, H)
_sig("nh5_type_add_enum", C.c_int, H, C.c_char_p, C.c_void_p)
_sig("nh5_type_of", H, H)
_sig("nh5_type_native", H, H)
_sig("nh5_type_info", C.c_int, H, C.POINTER(TypeInfo))
_sig("nh5_type_field", C.c_int, H, C.c_int, C.c_char_p, C.c_size_t, C.POINTER(C.c_size_t), C.POINTER(H))
_sig("nh5_type_base", H, H)
_sig("nh5_shape", C.c_int, H, U64P, U64P)
_sig("nh5_create", H, H, C.c_char_p, H, C.c_int, U64P, U64P, C.POINTER(CreateOpts))
_sig("nh5_read", C.c_int, H, H, U64P, U64P, U64P, C.c_void_p)
_sig("nh5_write", C.c_int, H, H, U64P, U64P, U64P, C.c_void_p)
_sig("nh5_resize", C.c_int, H, U64P)
_sig("nh5_create_virtual", H, H, C.c_char_p, H, C.c_int, U64P, U64P, C.c_void_p, C.c_int, C.POINTER(VSource))
_sig("nh5_layout", C.c_int, H, U64P)
_sig("nh5_nattrs", C.c_int64, H)
_sig("nh5_attr_name", C.c_int, H, C.c_int64, C.c_char_p, C.c_size_t)
_sig("nh5_attr", H, H, C.c_char_p)
_sig("nh5_attr_write", C.c_int, H, C.c_char_p, H, C.c_int, U64P, C.c_void_p)
_sig("nh5_attr_delete", C.c_int, H, C.c_char_p)
_sig("nh5_reclaim", C.c_int, H, C.c_void_p, C.c_uint64)
_sig("nh5_set_threads", None, C.c_int)
_sig("nh5_set_cache", None, C.c_uint64)

I8, U8, I16, U16, I32, U32, I64, U64, F32, F64, VSTR = [(3 << 40) | k for k in range(1, 12)]


class NeoH5Error(RuntimeError):
    pass


def _ck(v):
    if v < 0:
        raise NeoH5Error(lib.nh5_errmsg().decode(errors="replace"))
    return v


def _name(s):
    """a name for the library; one that is not UTF-8 is kept as keys() gave it"""
    return s.encode(errors="surrogateescape")


def _u64(seq):
    if seq is None:
        return None
    a = (C.c_uint64 * max(1, len(seq)))(*[int(x) for x in seq])
    return C.cast(a, U64P)


# ---------------------------------------------------------------- type mapping
class _T:
    """a decoded NeoH5 type tree with its numpy equivalent"""

    def __init__(self, h):
        ti = TypeInfo()
        _ck(lib.nh5_type_info(h, C.byref(ti)))
        self.cls, self.size, self.info = ti.cls, ti.size, ti
        self.fields, self.base, self.vlen = [], None, False
        if ti.cls == 6:
            for i in range(ti.nfields):
                nm = C.create_string_buffer(1024)
                off = C.c_size_t()
                ft = H()
                _ck(lib.nh5_type_field(h, i, nm, 1024, C.byref(off), C.byref(ft)))
                sub = _T(ft.value)
                lib.nh5_close(ft.value)
                self.fields.append((nm.value.decode(), off.value, sub))
                self.vlen |= sub.vlen
        elif ti.cls in (8, 9, 10, 11):
            b = _ck(lib.nh5_type_base(h))
            self.base = _T(b)
            lib.nh5_close(b)
            self.vlen = ti.cls == 9 or self.base.vlen
        if ti.cls == 3 and ti.is_vlen_str:
            self.vlen = True
        if ti.cls == 3 and not ti.is_vlen_str and ti.strpad == 2:
            self.vlen = True      # post-process: strip space padding like libhdf5 does

    def raw_dtype(self):
        """numpy dtype matching the in-memory bytes (pointers as uint64)"""
        c, ti = self.cls, self.info
        bo = ">" if ti.big_endian else "<"
        if c in (0, 4, 8) and c != 8:
            return np.dtype(bo + ("i" if ti.is_signed else "u") + str(self.size))
        if c == 8:
            return self.base.raw_dtype()
        if c == 1:
            return np.dtype(bo + "f" + str(self.size))
        if c == 3:
            return np.dtype("u8") if ti.is_vlen_str else np.dtype("S%d" % self.size)
        if c == 6:
            return np.dtype({"names": [f[0] for f in self.fields],
                             "formats": [f[2].raw_dtype() for f in self.fields],
                             "offsets": [f[1] for f in self.fields], "itemsize": self.size})
        if c == 10:
            return np.dtype((self.base.raw_dtype(), tuple(ti.dims[:ti.rank])))
        if c == 9:
            return np.dtype([("len", "u8"), ("p", "u8")])
        if c == 11:
            part = self.base.raw_dtype()
            if self.size in (8, 16):
                return np.dtype(part.str[0] + "c" + str(self.size))
            return np.dtype([("r", part), ("i", part)])       # numpy has no complex of this size
        return np.dtype("V%d" % self.size)

    def decode(self, a):
        """turn raw memory (pointers) into python/numpy values"""
        if not self.vlen:
            return a
        c = self.cls
        if c == 3 and not self.info.is_vlen_str:
            return np.char.rstrip(a, b" ").astype(a.dtype)
        if c == 3:
            out = np.empty(a.shape, dtype=object)
            for i, p in np.ndenumerate(a):
                out[i] = C.string_at(int(p)) if p else b""
            return out
        if c == 9:
            out = np.empty(a.shape, dtype=object)
            bd = self.base.raw_dtype()
            for i, v in np.ndenumerate(a):
                n, p = int(v["len"]), int(v["p"])
                buf = C.string_at(p, n * bd.itemsize) if n else b""
                out[i] = self.base.decode(np.frombuffer(buf, dtype=bd).copy())
            return out
        if c == 10:
            out = np.empty(a.shape[:a.ndim - self.info.rank] if a.ndim >= self.info.rank else a.shape, dtype=object)
            return self.base.decode(a)
        if c == 6:
            names = [f[0] for f in self.fields]
            out = np.empty(a.shape, dtype=[(n, object) for n in names])
            for n, _, sub in self.fields:
                out[n] = sub.decode(a[n]) if sub.vlen else list(a[n].ravel()) if a.ndim == 0 else a[n]
            return out
        return a


def _read(h, start=None, count=None, stride=None):
    mt = _ck(lib.nh5_type_native(_ck(lib.nh5_type_of(h))))
    try:
        t = _T(mt)
        dims = (C.c_uint64 * 32)()
        r = lib.nh5_shape(h, dims, None)
        shape = () if r <= 0 else tuple(dims[i] for i in range(r))
        if count is not None:
            shape = tuple(count)
        dt = t.raw_dtype()
        out = np.zeros(shape, dtype=dt)
        if r == -2:
            return out
        _ck(lib.nh5_read(h, mt, _u64(start), _u64(count), _u64(stride), out.ctypes.data_as(C.c_void_p)))
        if t.vlen:
            res = t.decode(out)
            lib.nh5_reclaim(mt, out.ctypes.data_as(C.c_void_p), out.size)
            return res
        return out
    finally:
        lib.nh5_close(mt)


def _type_for(dt, native_complex=False):
    """numpy dtype -> NeoH5 type handle (caller closes)"""
    dt = np.dtype(dt)
    if dt.kind in "iu":
        return _ck(lib.nh5_type_int(dt.itemsize, dt.kind == "i"))
    if dt.kind == "b":
        return _ck(lib.nh5_type_int(1, 0))
    if dt.kind == "f":
        return _ck(lib.nh5_type_float(dt.itemsize))
    if dt.kind == "S":
        return _ck(lib.nh5_type_string(dt.itemsize, 0))
    if dt.kind in "OU":
        return _ck(lib.nh5_type_string(0, 1))
    if dt.kind == "c" and native_complex:
        f = _ck(lib.nh5_type_float(dt.itemsize // 2))
        h = _ck(lib.nh5_type_complex(f))
        lib.nh5_close(f)
        return h
    if dt.kind == "c":
        h = _ck(lib.nh5_type_record(dt.itemsize))
        f = _ck(lib.nh5_type_float(dt.itemsize // 2))
        lib.nh5_type_add_field(h, b"r", 0, f)
        lib.nh5_type_add_field(h, b"i", dt.itemsize // 2, f)
        lib.nh5_close(f)
        return h
    if dt.subdtype is not None:
        b = _type_for(dt.subdtype[0])
        h = _ck(lib.nh5_type_array(b, len(dt.subdtype[1]), _u64(dt.subdtype[1])))
        lib.nh5_close(b)
        return h
    if dt.names:
        h = _ck(lib.nh5_type_record(dt.itemsize))
        for n in dt.names:
            sub, off = dt.fields[n][0], dt.fields[n][1]
            s = _type_for(sub)
            _ck(lib.nh5_type_add_field(h, n.encode(), off, s))
            lib.nh5_close(s)
        return h
    raise TypeError("unsupported dtype %s" % dt)


def _tobuf(data, dt):
    """numpy array -> (contiguous buffer, keepalive) using pointers for strings"""
    if dt.kind in "OU":
        flat = np.asarray(data, dtype=object).ravel()
        bufs = [C.create_string_buffer(x.encode() if isinstance(x, str) else bytes(x)) for x in flat]
        ptrs = np.array([C.addressof(b) for b in bufs], dtype=np.uint64)
        return ptrs, bufs
    a = np.ascontiguousarray(data, dtype=dt)
    return a, None


class _Attrs:
    def __init__(self, node):
        self._node = node

    @property
    def _h(self):
        return self._node.id

    def keys(self):
        n = _ck(lib.nh5_nattrs(self._h))
        out = []
        for i in range(n):
            b = C.create_string_buffer(65536)
            lib.nh5_attr_name(self._h, i, b, 65536)
            out.append(b.value.decode(errors="surrogateescape"))
        return out

    def __iter__(self):
        return iter(self.keys())

    def __contains__(self, k):
        return k in self.keys()

    def __getitem__(self, k):
        a = _ck(lib.nh5_attr(self._h, _name(k)))
        try:
            v = _read(a)
            return v[()] if v.ndim == 0 else v
        finally:
            lib.nh5_close(a)

    def __setitem__(self, k, v):
        a = np.asarray(v)
        if a.dtype.kind == "U":
            a = a.astype(object)
        t = _type_for(a.dtype)
        buf, keep = _tobuf(a, a.dtype)
        try:
            _ck(lib.nh5_attr_write(self._h, _name(k), t, a.ndim, _u64(a.shape), buf.ctypes.data_as(C.c_void_p)))
        finally:
            lib.nh5_close(t)

    def __delitem__(self, k):
        _ck(lib.nh5_attr_delete(self._h, _name(k)))


class _Node:
    def __init__(self, h, name):
        self.id, self.name = h, name

    @property
    def attrs(self):
        return _Attrs(self)

    def close(self):
        if self.id > 0:
            lib.nh5_close(self.id)
            self.id = -1

    def __del__(self):
        try:
            self.close()
        except Exception:
            pass


class Dataset(_Node):
    @property
    def shape(self):
        d = (C.c_uint64 * 32)()
        r = _ck(lib.nh5_shape(self.id, d, None)) if lib.nh5_shape(self.id, d, None) != -2 else -2
        return None if r == -2 else tuple(d[i] for i in range(r))

    @property
    def maxshape(self):
        d, m = (C.c_uint64 * 32)(), (C.c_uint64 * 32)()
        r = lib.nh5_shape(self.id, d, m)
        return tuple(None if m[i] == 2**64 - 1 else m[i] for i in range(max(r, 0)))

    @property
    def chunks(self):
        c = (C.c_uint64 * 32)()
        lay = lib.nh5_layout(self.id, c)
        return tuple(c[i] for i in range(len(self.shape))) if lay == 2 else None

    def _box(self, key):
        shape = self.shape
        if key is Ellipsis or key == () or shape == ():
            return None, None, None, None
        if not isinstance(key, tuple):
            key = (key,)
        if Ellipsis in key:
            i = key.index(Ellipsis)
            key = key[:i] + (slice(None),) * (len(shape) - len(key) + 1) + key[i + 1:]
        key = key + (slice(None),) * (len(shape) - len(key))
        st, cn, sd, squeeze = [], [], [], []
        for k, n in zip(key, shape):
            if isinstance(k, slice):
                a, b, s = k.indices(n)
                if s <= 0:
                    raise IndexError("only positive steps are supported")
                st.append(a); sd.append(s); cn.append(max(0, (b - a + s - 1) // s)); squeeze.append(False)
            else:
                k = int(k)
                if k < 0:
                    k += n
                st.append(k); sd.append(1); cn.append(1); squeeze.append(True)
        return st, cn, sd, squeeze

    def __getitem__(self, key):
        st, cn, sd, sq = self._box(key)
        a = _read(self.id, st, cn, sd)
        if sq:
            a = a.reshape([c for c, s in zip(cn, sq) if not s])
        return a[()] if isinstance(a, np.ndarray) and a.ndim == 0 else a

    def __setitem__(self, key, value):
        st, cn, sd, sq = self._box(key)
        mt = _ck(lib.nh5_type_native(_ck(lib.nh5_type_of(self.id))))
        try:
            t = _T(mt)
            v = np.asarray(value)
            if v.dtype.kind == "c" and t.raw_dtype().names:
                h = v.dtype.itemsize // 2
                v = np.ascontiguousarray(v).view(np.dtype([("r", "<f%d" % h), ("i", "<f%d" % h)]))
            if t.cls == 3 and t.info.is_vlen_str:
                buf, keep = _tobuf(v, np.dtype(object))
            else:
                buf, keep = _tobuf(v, t.raw_dtype())
                if cn is not None:
                    buf = np.ascontiguousarray(np.broadcast_to(buf, tuple(cn)))
            _ck(lib.nh5_write(self.id, mt, _u64(st), _u64(cn), _u64(sd), buf.ctypes.data_as(C.c_void_p)))
        finally:
            lib.nh5_close(mt)

    def resize(self, shape):
        _ck(lib.nh5_resize(self.id, _u64(shape)))

    def __len__(self):
        return self.shape[0]


class Datatype(_Node):
    """a committed (named) datatype"""

    @property
    def dtype(self):
        return _T(self.id).raw_dtype()


class Group(_Node):
    def __getitem__(self, path):
        h = _ck(lib.nh5_get(self.id, _name(path)))
        k = lib.nh5_kind(h)
        nm = path if path.startswith("/") else (self.name.rstrip("/") + "/" + path)
        if k == 2:
            return Group(h, nm)
        if k == 5:
            return Dataset(h, nm)
        if k == 3:
            return Datatype(h, nm)
        lib.nh5_close(h)
        raise KeyError(path)

    def __contains__(self, path):
        return lib.nh5_exists(self.id, _name(path)) == 1

    def keys(self):
        n = _ck(lib.nh5_nchildren(self.id))
        out = []
        for i in range(n):
            b = C.create_string_buffer(65536)
            k = C.c_int()
            lib.nh5_child(self.id, i, b, 65536, C.byref(k))
            out.append(b.value.decode(errors="surrogateescape"))
        return out

    def items(self):
        return [(k, self[k]) for k in self.keys()]

    def __iter__(self):
        return iter(self.keys())

    def create_group(self, path):
        return Group(_ck(lib.nh5_mkgroup(self.id, _name(path))), path)

    def create_dataset(self, path, shape=None, dtype=None, data=None, chunks=None, maxshape=None,
                       compression=None, shuffle=False, fletcher32=False, fillvalue=None, layout=-1,
                       nbit=False, scaleoffset=None, native_complex=False):
        """native_complex stores complex numbers in HDF5 2.0's own type, which older versions of
        HDF5 cannot read, instead of a record with the members r and i"""
        if data is not None:
            data = np.asarray(data)
            if data.dtype.kind == "U":
                data = data.astype(object)
            shape = data.shape if shape is None else shape
            dtype = data.dtype if dtype is None else dtype
        dt = np.dtype(dtype if dtype is not None else "f8")
        t = _type_for(dt, native_complex)
        o = CreateOpts()
        o.layout = 2 if (chunks or maxshape or compression is not None or shuffle or fletcher32 or nbit
                         or scaleoffset is not None) else layout
        if chunks and chunks is not True:
            o.chunk = _u64(chunks)
        o.lzf, o.nbit = int(compression == "lzf"), int(bool(nbit))
        o.scaleoffset, o.scale = int(scaleoffset is not None), int(scaleoffset or 0)
        o.deflate = -1 if compression in (None, "lzf") else (4 if compression in ("gzip", True) else int(compression))
        o.shuffle, o.fletcher32 = int(bool(shuffle)), int(bool(fletcher32))
        fv = None
        if fillvalue is not None:
            fv = np.array(fillvalue, dtype=dt.newbyteorder("="))      # files made here are in native order
            o.fill = fv.ctypes.data
        mx = None
        if maxshape is not None:
            mx = _u64([2**64 - 1 if m is None else m for m in maxshape])
        try:
            h = _ck(lib.nh5_create(self.id, _name(path), t, len(shape), _u64(shape), mx, C.byref(o)))
        finally:
            lib.nh5_close(t)
        d = Dataset(h, path)
        if data is not None and data.size:
            d[...] = data
        return d

    def create_virtual(self, path, shape, dtype, sources, maxshape=None, fillvalue=None):
        """a dataset that shows parts of others. Each source is (where, file, dataset, extent, part):
        where in the new dataset, and which part of the source, as a tuple of slices or None for
        all of it. A slice without an end is unlimited where maxshape (for where) or the extent
        is None: the dataset then grows with the source, or with the number of sources if a name
        contains %b"""
        def slab(key, dims):
            if key is None and None not in dims:
                return None, None, None
            key = () if key is None else tuple(key)
            key = key + (slice(None),) * (len(dims) - len(key))
            st, cn, sd = [], [], []
            for k, n in zip(key, dims):
                k = slice(k, k + 1) if not isinstance(k, slice) else k
                a, s = k.start or 0, k.step or 1
                st.append(a)
                sd.append(s)
                if k.stop is None and n is None:
                    cn.append(2**64 - 1)
                else:
                    cn.append(max(0, ((n if k.stop is None else k.stop) - a + s - 1) // s))
            return _u64(st), _u64(cn), _u64(sd)

        grow = shape if maxshape is None else [None if m is None else n for n, m in zip(shape, maxshape)]
        v = (VSource * max(1, len(sources)))()
        for o, (where, file, dset, extent, part) in zip(v, sources):
            o.file, o.dataset = os.fspath(file).encode(), dset.encode()
            o.start, o.count, o.stride = slab(where, grow)
            o.src_rank, o.src_dims = len(extent), _u64([1 if n is None else n for n in extent])
            o.src_start, o.src_count, o.src_stride = slab(part, extent)
        dt = np.dtype(dtype)
        fv = None if fillvalue is None else np.array(fillvalue, dtype=dt.newbyteorder("="))
        mx = None if maxshape is None else _u64([2**64 - 1 if m is None else m for m in maxshape])
        t = _type_for(dt)
        try:
            h = _ck(lib.nh5_create_virtual(self.id, _name(path), t, len(shape), _u64(shape), mx,
                                           None if fv is None else fv.ctypes.data, len(sources), v))
        finally:
            lib.nh5_close(t)
        return Dataset(h, path)

    def __setitem__(self, path, data):
        self.create_dataset(path, data=data)

    def __delitem__(self, path):
        _ck(lib.nh5_unlink(self.id, _name(path)))


class File(Group):
    def __init__(self, path, mode="r"):
        Group.__init__(self, _ck(lib.nh5_open(os.fspath(path).encode(), mode.encode())), "/")

    def flush(self):
        _ck(lib.nh5_flush(self.id))

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()
