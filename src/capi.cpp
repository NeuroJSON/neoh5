/*
 * NeoH5 - handle table and the native C API
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "handles.hpp"
#include "jdata.hpp"
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#ifndef _WIN32
    #include <climits>
#endif

namespace nh5 {

thread_local std::string g_err;
bool g_errprint = false;

static std::mutex g_tmx;
static std::unordered_map<nh5_t, Ent> g_tab;
static u64 g_next[16] = {0};

/* predefined types live at (NH5_TYPE << 40) | k */
static TypeP predef(nh5_t id);

nh5_t newId(int kind, const Ent& e0) {
    std::lock_guard<std::mutex> lk(g_tmx);
    Ent e = e0;
    e.kind = kind;
    nh5_t id = ((nh5_t)kind << 40) | (nh5_t)(0x10000 + (++g_next[kind & 15]));
    g_tab[id] = e;
    return id;
}
bool valid(nh5_t id) {
    std::lock_guard<std::mutex> lk(g_tmx);
    return g_tab.count(id) || predef(id);
}
Ent* ent(nh5_t id, int kind) {
    std::lock_guard<std::mutex> lk(g_tmx);
    auto it = g_tab.find(id);
    if (it == g_tab.end()) {
        fail("invalid identifier %lld", (long long)id);
    }
    if (kind && it->second.kind != kind) {
        fail("identifier %lld has the wrong type", (long long)id);
    }
    return &it->second;
}
int kindOf(nh5_t id) {
    if (predef(id)) {
        return NH5_TYPE;
    }
    std::lock_guard<std::mutex> lk(g_tmx);
    auto it = g_tab.find(id);
    return it == g_tab.end() ? -1 : it->second.kind;
}
int release(nh5_t id) {
    Ent dead;
    {
        std::lock_guard<std::mutex> lk(g_tmx);
        auto it = g_tab.find(id);
        if (it == g_tab.end()) {
            if (predef(id)) {
                return 0;
            }
            fail("invalid identifier %lld", (long long)id);
        }
        if (--it->second.refc > 0) {
            return it->second.refc;
        }
        dead = it->second;
        g_tab.erase(it);
    }
    // the sources of a virtual dataset stay open for as long as handles to it do
    if (dead.ds && !dead.ds->vopen.empty() && dead.ds.use_count() == 2) {      // this one and the file's
        dead.ds->vopen.clear();
    }
    // a file handle going away flushes even if objects keep it alive (weak close)
    if (dead.kind == NH5_FILE && dead.file && dead.file->rw) {
        dead.file->flush();
    }
    return 0;
}
void forEachId(const std::function<void(nh5_t, Ent&)>& fn) {
    std::vector<nh5_t> ids;
    {
        std::lock_guard<std::mutex> lk(g_tmx);
        for (auto it = g_tab.begin(); it != g_tab.end(); ++it) {
            ids.push_back(it->first);
        }
    }
    std::sort(ids.begin(), ids.end());
    for (size_t i = 0; i < ids.size(); i++) {
        Ent* e = nullptr;
        {
            std::lock_guard<std::mutex> lk(g_tmx);
            auto it = g_tab.find(ids[i]);
            if (it != g_tab.end()) {
                e = &it->second;
            }
        }
        if (e) {
            fn(ids[i], *e);
        }
    }
}

void setError(const char* where, const std::exception& e) {
    g_err = std::string(where) + ": " + e.what();
    if (g_errprint) {
        fprintf(stderr, "NeoH5-DIAG: error in %s\n", g_err.c_str());
    }
}

/* ---------------------------------------------------------------- predefined types */
static TypeP predef(nh5_t id) {
    static std::vector<TypeP> t;
    static std::once_flag once;
    std::call_once(once, [] {
        t.resize(64);
        t[1] = mkint(1, true);
        t[2] = mkint(1, false);
        t[3] = mkint(2, true);
        t[4] = mkint(2, false);
        t[5] = mkint(4, true);
        t[6] = mkint(4, false);
        t[7] = mkint(8, true);
        t[8] = mkint(8, false);
        t[9] = mkfloat(4);
        t[10] = mkfloat(8);
        t[11] = mkstr(0, true, 0, 1);
        t[12] = mklongdouble();
        for (int k = 0; k < 4; k++) {            // bitfields 8..64
            t[13 + k] = mkint(1 << k, false);
            t[13 + k]->cls = T_BITS;
        }
        t[17] = TypeP(new Type());
        t[17]->cls = T_OPAQUE;
        t[17]->size = 1;
        t[18] = mkint(8, false);
        t[19] = mkint(8, false);
        t[20] = mkint(8, true);
        t[21] = mkint(4, true);
        t[22] = mkint(1, false);
        for (int k = 0; k < 4; k++) {            // STD_I*/U* LE/BE
            int sz = 1 << k;
            t[30 + 2 * k] = mkint(sz, true, false);
            t[31 + 2 * k] = mkint(sz, true, true);
            t[38 + 2 * k] = mkint(sz, false, false);
            t[39 + 2 * k] = mkint(sz, false, true);
            t[46 + 2 * k] = mkint(sz, false, false);
            t[46 + 2 * k]->cls = T_BITS;
            t[47 + 2 * k] = mkint(sz, false, true);
            t[47 + 2 * k]->cls = T_BITS;
        }
        t[54] = mkfloat(4, false);
        t[55] = mkfloat(4, true);
        t[56] = mkfloat(8, false);
        t[57] = mkfloat(8, true);
        t[58] = mkstr(1, false, 0, 0);
        t[59] = mkstr(1, false, 2, 0);
        t[60] = TypeP(new Type());
        t[60]->cls = T_REF;
        t[60]->size = 8;
        t[61] = TypeP(new Type());
        t[61]->cls = T_REF;
        t[61]->size = 12;
        t[61]->rtype = 1;
        t[62] = mkfloat(2, false);
        t[63] = mkfloat(2, true);
        for (size_t i = 1; i < t.size(); i++)
            if (t[i]) {
                t[i]->locked = true;
            }
    });
    if ((id >> 40) != NH5_TYPE) {
        return TypeP();
    }
    u64 k = (u64)id & 0xffffffffffull;
    return k < t.size() ? t[(size_t)k] : TypeP();
}

TypeP typeOf(nh5_t id) {
    TypeP p = predef(id);
    if (p) {
        return p;
    }
    Ent* e = ent(id);
    if (e->kind == NH5_TYPE) {
        return e->type;
    }
    fail("identifier %lld is not a datatype", (long long)id);
}

TypeP mtypeOfFile(const TypeP& ft) {
    TypeP m = memLayout(ft);
    if (m == ft) {
        m = TypeP(new Type(*ft));
    }
    m->locked = false;
    return m;
}

/* ---------------------------------------------------------------- shared operations */
static std::mutex g_fmx;
static std::map<std::string, std::weak_ptr<File> > g_files;

static std::string canon(const std::string& p) {
#ifndef _WIN32
    char buf[PATH_MAX];
    if (realpath(p.c_str(), buf)) {
        return buf;
    }
#else
    char buf[_MAX_PATH];
    if (_fullpath(buf, p.c_str(), sizeof(buf))) {      // one form for each way to write a path
        return buf;
    }
#endif
    return p;
}

FileP openFile(const std::string& path, bool rw) {
    std::lock_guard<std::mutex> lk(g_fmx);
    std::string c = canon(path);
    auto it = g_files.find(c);
    if (it != g_files.end()) {
        if (FileP f = it->second.lock()) {
            if (rw && !f->rw) {
                fail("file '%s' is already open read-only", path.c_str());
            }
            return f;
        }
    }
    FileP f = File::open(path, rw);
    g_files[c] = f;
    return f;
}

FileP createFile(const std::string& path, bool excl, u64 ub) {
    std::lock_guard<std::mutex> lk(g_fmx);
    std::string c = canon(path);
    auto it = g_files.find(c);
    if (it != g_files.end() && it->second.lock()) {
        fail("file '%s' is already open", path.c_str());
    }
    FileP f = File::create(path, excl, ub);
    g_files[canon(path)] = f;
    return f;
}

Ent& locOf(nh5_t loc, File*& f, NodeP& n) {
    Ent* e = ent(loc);
    if (!e->file) {
        fail("identifier is not a location");
    }
    f = e->file.get();
    if (e->kind == NH5_FILE) {
        n = f->node(f->root);
    } else if (e->kind == NH5_ATTR) {
        n = e->attr->node;
    } else if (e->node) {
        n = e->node;
    } else {
        fail("identifier is not a location");
    }
    return *e;
}

std::string joinPath(const std::string& base, const std::string& rel) {
    if (!rel.empty() && rel[0] == '/') {
        return rel;
    }
    if (rel.empty() || rel == ".") {
        return base.empty() ? "/" : base;
    }
    std::string b = base.empty() ? "/" : base;
    if (b[b.size() - 1] != '/') {
        b += "/";
    }
    return b + rel;
}

NodeP mkgroups(File*& f, NodeP from, const std::string& path, bool parents, std::string& leaf, NodeP& parent) {
    std::vector<std::string> comp;
    size_t i = 0;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') {
            i++;
        }
        size_t j = path.find('/', i);
        if (j == std::string::npos) {
            j = path.size();
        }
        if (j > i && path.substr(i, j - i) != ".") {
            comp.push_back(path.substr(i, j - i));
        }
        i = j;
    }
    if (comp.empty()) {
        fail("empty object name");
    }
    NodeP cur = (path[0] == '/') ? f->node(f->root) : from;
    for (size_t k = 0; k + 1 < comp.size(); k++) {
        Link l;
        if (findLink(*cur, comp[k], l)) {
            cur = walk(f, cur, comp[k]);
            f = cur->f;
            if (cur->kind() != N_GROUP) {
                fail("'%s' is not a group", comp[k].c_str());
            }
        } else {
            if (!parents) {
                fail("parent group '%s' does not exist", comp[k].c_str());
            }
            NodeP g = f->newNode(160);
            makeGroup(*g);
            Link nl;
            nl.name = comp[k];
            nl.addr = g->addr;
            addLink(*cur, nl);
            cur = g;
        }
    }
    leaf = comp.back();
    parent = cur;
    return cur;
}

DatasetP datasetOf(File* f, const NodeP& n) {
    auto it = f->dsets.find(n->addr);
    if (it != f->dsets.end()) {
        return it->second;
    }
    DatasetP d(new Dataset(f->node(n->addr)));     // not n, which may keep the file open
    f->dsets[n->addr] = d;
    return d;
}

nh5_t openNode(const FileP& from, const NodeP& n, const std::string& path) {
    const FileP f = n->f == from.get() ? from : n->f->shared_from_this();
    Ent e;
    e.file = f;
    e.node = n;
    e.path = path;
    switch (n->kind()) {
        case N_GROUP:
            return newId(NH5_GROUP, e);
        case N_DATASET:
            e.ds = datasetOf(f.get(), n);
            e.ds->refreshVirtual();
            return newId(NH5_DATASET, e);
        case N_TYPE: {
            Msg* m = n->find(M_DTYPE);
            e.type = decodeTypeMsg(m->data, m->flags, f.get());
            e.type = mtypeOfFile(e.type);
            e.type->named = n->addr;
            e.type->nfile = f.get();
            e.type->locked = true;
            return newId(NH5_TYPE, e);
        }
        default:
            if (n->addr == f->root) {
                return newId(NH5_GROUP, e);
            }
            fail("object '%s' has an unknown type", path.c_str());
    }
}

} // namespace nh5

using namespace nh5;

/* ================================================================ native API */
extern "C" {

const char* nh5_errmsg(void) {
    return g_err.c_str();
}
const char* nh5_version(void) {
    return "NeoH5 0.2.0";
}

nh5_t nh5_open(const char* path, const char* mode) {
    NH5_TRY
    std::string m = mode ? mode : "r";
    Ent e;
    e.path = "/";
    if (m == "w" || m == "x") {
        e.file = createFile(path, m == "x", 0);
        e.intent = 1;
    } else {
        if (m != "r" && m != "r+" && m != "a") {
            fail("unknown mode '%s'", m.c_str());
        }
        e.file = openFile(path, m == "r+" || m == "a");
        e.intent = e.file->rw ? 1 : 0;
    }
    return newId(NH5_FILE, e);
    NH5_CATCH("nh5_open", -1)
}

int nh5_flush(nh5_t file) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(file, f, n);
    f->flush();
    return 0;
    NH5_CATCH("nh5_flush", -1)
}

int nh5_close(nh5_t h) {
    NH5_TRY
    release(h);
    return 0;
    NH5_CATCH("nh5_close", -1)
}

int nh5_is_jdata(const char* path) {
    return isJData(path) ? 1 : 0;
}

int nh5_is_hdf5(const char* path) {
    return isHDF5(path) ? 1 : 0;
}

int nh5_kind(nh5_t h) {
    return kindOf(h);
}

nh5_t nh5_get(nh5_t loc, const char* path) {
    NH5_TRY
    File* f;
    NodeP n;
    Ent& e = locOf(loc, f, n);
    NodeP t = walk(f, n, path);
    return openNode(e.file, t, joinPath(e.path, path));
    NH5_CATCH("nh5_get", -1)
}

int nh5_exists(nh5_t loc, const char* path) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(loc, f, n);
    try {
        walk(f, n, path);
        return 1;
    } catch (Error&) {
        return 0;
    }
    NH5_CATCH("nh5_exists", -1)
}

nh5_t nh5_mkgroup(nh5_t loc, const char* path) {
    NH5_TRY
    File* f;
    NodeP n;
    Ent& e = locOf(loc, f, n);
    std::string leaf;
    NodeP parent;
    mkgroups(f, n, path, true, leaf, parent);
    NodeP g = f->newNode(160);
    makeGroup(*g);
    Link l;
    l.name = leaf;
    l.addr = g->addr;
    addLink(*parent, l);
    return openNode(e.file, g, joinPath(e.path, path));
    NH5_CATCH("nh5_mkgroup", -1)
}

int64_t nh5_nchildren(nh5_t group) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(group, f, n);
    return (int64_t)listLinks(*n).size();
    NH5_CATCH("nh5_nchildren", -1)
}

int nh5_child(nh5_t group, int64_t i, char* name, size_t cap, int* kind) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(group, f, n);
    std::vector<Link> v = listLinks(*n);
    if (i < 0 || (size_t)i >= v.size()) {
        fail("index out of range");
    }
    const Link& l = v[(size_t)i];
    if (name && cap) {
        snprintf(name, cap, "%s", l.name.c_str());
    }
    if (kind) {
        if (l.kind == 1) {
            *kind = -2;
        } else if (l.kind == 64) {
            *kind = -3;
        } else {
            NodeKind k = f->node(l.addr)->kind();
            *kind = k == N_GROUP ? NH5_GROUP : (k == N_DATASET ? NH5_DATASET : (k == N_TYPE ? NH5_TYPE : -1));
        }
    }
    return (int)l.name.size();
    NH5_CATCH("nh5_child", -1)
}

int nh5_unlink(nh5_t loc, const char* path) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(loc, f, n);
    std::string leaf;
    NodeP parent;
    mkgroups(f, n, path, false, leaf, parent);
    if (!delLink(*parent, leaf)) {
        fail("'%s' does not exist", path);
    }
    return 0;
    NH5_CATCH("nh5_unlink", -1)
}

int nh5_softlink(nh5_t loc, const char* path, const char* target) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(loc, f, n);
    std::string leaf;
    NodeP parent;
    mkgroups(f, n, path, true, leaf, parent);
    Link l;
    l.name = leaf;
    l.kind = 1;
    l.target = target;
    addLink(*parent, l);
    return 0;
    NH5_CATCH("nh5_softlink", -1)
}

int nh5_extlink(nh5_t loc, const char* path, const char* file, const char* target) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(loc, f, n);
    std::string leaf;
    NodeP parent;
    mkgroups(f, n, path, true, leaf, parent);
    Link l;
    l.name = leaf;
    l.kind = 64;
    l.extfile = file;
    l.target = target;
    addLink(*parent, l);
    return 0;
    NH5_CATCH("nh5_extlink", -1)
}

int nh5_hardlink(nh5_t loc, const char* path, nh5_t node) {
    NH5_TRY
    File* f;
    NodeP n, t;
    locOf(loc, f, n);
    File* f2;
    locOf(node, f2, t);
    if (f != f2) {
        fail("hard links cannot cross files");
    }
    std::string leaf;
    NodeP parent;
    mkgroups(f, n, path, true, leaf, parent);
    if (f != f2) {
        fail("hard links cannot cross files");
    }
    Link l;
    l.name = leaf;
    l.addr = t->addr;
    addLink(*parent, l);
    return 0;
    NH5_CATCH("nh5_hardlink", -1)
}

static nh5_t newType(const TypeP& t) {
    Ent e;
    e.type = t;
    return newId(NH5_TYPE, e);
}

nh5_t nh5_type_int(int bytes, int is_signed) {
    NH5_TRY
    if (bytes != 1 && bytes != 2 && bytes != 4 && bytes != 8) {
        fail("integer size must be 1, 2, 4 or 8");
    }
    return newType(mkint(bytes, is_signed != 0));
    NH5_CATCH("nh5_type_int", -1)
}
nh5_t nh5_type_float(int bytes) {
    NH5_TRY
    return newType(bytes > 8 && bytes == (int)sizeof(long double) ? mklongdouble() : mkfloat(bytes));
    NH5_CATCH("nh5_type_float", -1)
}
nh5_t nh5_type_string(size_t len, int utf8) {
    NH5_TRY
    return newType(mkstr(len, len == 0, len == 0 ? 0 : 1, utf8 ? 1 : 0));
    NH5_CATCH("nh5_type_string", -1)
}
nh5_t nh5_type_record(size_t size) {
    NH5_TRY
    TypeP t(new Type());
    t->cls = T_COMPOUND;
    t->size = size;
    return newType(t);
    NH5_CATCH("nh5_type_record", -1)
}
int nh5_type_add_field(nh5_t rec, const char* name, size_t off, nh5_t ftype) {
    NH5_TRY
    TypeP t = typeOf(rec), ft = typeOf(ftype);
    if (t->locked || t->cls != T_COMPOUND) {
        fail("not a modifiable record type");
    }
    if (off + ft->size > t->size) {
        fail("field does not fit in the record");
    }
    Field fl;
    fl.name = name;
    fl.off = off;
    fl.type = clone(ft);
    t->fields.push_back(fl);
    return 0;
    NH5_CATCH("nh5_type_add_field", -1)
}
nh5_t nh5_type_array(nh5_t base, int rank, const uint64_t* dims) {
    NH5_TRY
    TypeP b = typeOf(base);
    TypeP t(new Type());
    t->cls = T_ARRAY;
    t->base = clone(b);
    u64 n = 1;
    for (int i = 0; i < rank; i++) {
        t->adims.push_back(dims[i]);
        n *= dims[i];
    }
    t->size = (size_t)(n * b->size);
    return newType(t);
    NH5_CATCH("nh5_type_array", -1)
}
nh5_t nh5_type_complex(nh5_t part) {
    NH5_TRY
    return newType(mkcomplex(typeOf(part)));
    NH5_CATCH("nh5_type_complex", -1)
}
nh5_t nh5_type_list(nh5_t base) {
    NH5_TRY
    TypeP t(new Type());
    t->cls = T_VLEN;
    t->base = clone(typeOf(base));
    t->size = sizeof(size_t) + sizeof(void*);
    return newType(t);
    NH5_CATCH("nh5_type_list", -1)
}
nh5_t nh5_type_enum(nh5_t base) {
    NH5_TRY
    TypeP b = typeOf(base);
    if (b->cls != T_INT) {
        fail("enum base must be an integer");
    }
    TypeP t(new Type());
    t->cls = T_ENUM;
    t->base = clone(b);
    t->size = b->size;
    return newType(t);
    NH5_CATCH("nh5_type_enum", -1)
}
int nh5_type_add_enum(nh5_t en, const char* name, const void* value) {
    NH5_TRY
    TypeP t = typeOf(en);
    if (t->locked || t->cls != T_ENUM) {
        fail("not a modifiable enum type");
    }
    Field fl;
    fl.name = name;
    fl.off = 0;
    fl.type = t->base;
    t->fields.push_back(fl);
    t->evals.push_back(Bytes((const u8*)value, (const u8*)value + t->size));
    return 0;
    NH5_CATCH("nh5_type_add_enum", -1)
}

static TypeP storedType(nh5_t h, std::shared_ptr<Shape>* sp = nullptr) {
    Ent* e = ent(h);
    if (e->kind == NH5_DATASET) {
        if (sp) {
            sp->reset(new Shape(e->ds->space));
        }
        return e->ds->ftype;
    }
    if (e->kind == NH5_ATTR) {
        Attr a;
        if (!findAttr(*e->attr->node, e->attr->name, a)) {
            fail("attribute '%s' no longer exists", e->attr->name.c_str());
        }
        if (sp) {
            sp->reset(new Shape(a.shape));
        }
        return a.type;
    }
    fail("not a dataset or attribute");
}

nh5_t nh5_type_of(nh5_t h) {
    NH5_TRY
    return newType(mtypeOfFile(storedType(h)));
    NH5_CATCH("nh5_type_of", -1)
}
nh5_t nh5_type_native(nh5_t type) {
    NH5_TRY
    return newType(nativeOf(typeOf(type)));
    NH5_CATCH("nh5_type_native", -1)
}
int nh5_type_info(nh5_t type, nh5_typeinfo* info) {
    NH5_TRY
    TypeP t = typeOf(type);
    memset(info, 0, sizeof(*info));
    info->cls = t->cls;
    info->size = t->size;
    info->is_signed = t->cls == T_INT && t->sign;
    info->big_endian = t->be;
    info->is_vlen_str = t->cls == T_STRING && t->vstr;
    info->utf8 = t->cset == 1;
    info->nfields = (int)t->fields.size();
    info->rank = (int)t->adims.size();
    info->strpad = t->strpad;
    for (size_t i = 0; i < t->adims.size() && i < 32; i++) {
        info->dims[i] = t->adims[i];
    }
    return 0;
    NH5_CATCH("nh5_type_info", -1)
}
int nh5_type_field(nh5_t type, int i, char* name, size_t cap, size_t* off, nh5_t* ftype) {
    NH5_TRY
    TypeP t = typeOf(type);
    if (i < 0 || (size_t)i >= t->fields.size()) {
        fail("field index out of range");
    }
    if (name && cap) {
        snprintf(name, cap, "%s", t->fields[i].name.c_str());
    }
    if (off) {
        *off = t->fields[i].off;
    }
    if (ftype) {
        *ftype = t->cls == T_ENUM ? -1 : newType(clone(t->fields[i].type));
    }
    return (int)t->fields[i].name.size();
    NH5_CATCH("nh5_type_field", -1)
}
nh5_t nh5_type_base(nh5_t type) {
    NH5_TRY
    TypeP t = typeOf(type);
    if (!t->base) {
        fail("type has no base type");
    }
    return newType(clone(t->base));
    NH5_CATCH("nh5_type_base", -1)
}
int nh5_type_equal(nh5_t a, nh5_t b) {
    NH5_TRY
    return same(*typeOf(a), *typeOf(b)) ? 1 : 0;
    NH5_CATCH("nh5_type_equal", -1)
}

int nh5_shape(nh5_t h, uint64_t* dims, uint64_t* maxdims) {
    NH5_TRY
    std::shared_ptr<Shape> s;
    storedType(h, &s);
    if (s->cls == 0) {
        return -2;
    }
    for (int i = 0; i < s->rank(); i++) {
        if (dims) {
            dims[i] = s->dims[i];
        }
        if (maxdims) {
            maxdims[i] = i < (int)s->maxdims.size() ? s->maxdims[i] : s->dims[i];
        }
    }
    return s->rank();
    NH5_CATCH("nh5_shape", -1)
}

/* rank 0 is a scalar, -2 a null shape (the codes of nh5_shape) */
static Shape shapeOf(int rank, const uint64_t* dims, const uint64_t* maxdims) {
    Shape s;
    if (rank > 32 || (rank < 0 && rank != -2)) {
        fail("rank %d is not between 0 and 32", rank);
    }
    s.cls = rank > 0 ? 2 : rank == 0 ? 1 : 0;
    if (rank > 0) {
        s.dims.assign(dims, dims + rank);
        s.maxdims.assign(maxdims ? maxdims : dims, (maxdims ? maxdims : dims) + rank);
    }
    return s;
}

nh5_t nh5_create(nh5_t loc, const char* path, nh5_t type, int rank, const uint64_t* dims,
                 const uint64_t* maxdims, const nh5_create_opts* o) {
    NH5_TRY
    File* f;
    NodeP n;
    Ent& e = locOf(loc, f, n);
    TypeP t = typeOf(type);
    const Shape sp = shapeOf(rank, dims, maxdims);
    DCreate opt;
    if (o) {
        opt.layout = o->layout;
        if (o->chunk) {
            opt.chunk.assign(o->chunk, o->chunk + rank);
        }
        if (o->nbit || o->scaleoffset) {       // these need the elements as they are: first
            Filter fl;
            fl.id = o->scaleoffset ? F_SCALEOFFSET : F_NBIT;
            fl.flags = 1;
            if (o->scaleoffset) {
                fl.cd.push_back(t->cls == T_FLOAT ? 0 : 2);
                fl.cd.push_back((u32)o->scale);
            }
            opt.filters.push_back(fl);
        }
        if (o->shuffle) {
            Filter fl;
            fl.id = 2;
            fl.flags = 1;
            opt.filters.push_back(fl);
        }
        if (o->deflate >= 0) {
            Filter fl;
            fl.id = 1;
            fl.flags = 1;
            fl.cd.push_back((u32)o->deflate);
            opt.filters.push_back(fl);
        }
        if (o->lzf) {
            Filter fl;
            fl.id = F_LZF;
            fl.flags = 1;
            opt.filters.push_back(fl);
        }
        if (o->fletcher32) {
            Filter fl;
            fl.id = 3;
            fl.flags = 0;
            opt.filters.push_back(fl);
        }
        if (o->fill) {
            opt.fill.assign((const u8*)o->fill, (const u8*)o->fill + t->size);
            opt.filltype = t;
        }
    }
    std::string leaf;
    NodeP parent;
    mkgroups(f, n, path, true, leaf, parent);
    Link dummy;
    if (findLink(*parent, leaf, dummy)) {
        fail("'%s' already exists", path);
    }
    NodeP dn;
    DatasetP d = createDataset(f, t, sp, opt, dn);
    Link l;
    l.name = leaf;
    l.addr = dn->addr;
    addLink(*parent, l);
    Ent de;
    de.file = f->shared_from_this();
    de.node = dn;
    de.ds = d;
    de.path = joinPath(e.path, path);
    return newId(NH5_DATASET, de);
    NH5_CATCH("nh5_create", -1)
}

static Shape boxSel(const Shape& base, const uint64_t* start, const uint64_t* count, const uint64_t* stride) {
    Shape s = base;
    s.sel = SEL_ALL;
    if (!start && !count) {
        return s;
    }
    int r = s.rank();
    Slab sl;
    sl.op = OP_SET;
    for (int i = 0; i < r; i++) {
        sl.start.push_back(start ? start[i] : 0);
        sl.stride.push_back(stride ? stride[i] : 1);
        sl.count.push_back(count ? count[i] : s.dims[i] - sl.start[i]);
        sl.block.push_back(1);
        if (!sl.stride[i]) {
            fail("a stride cannot be zero");
        }
        const u64 room = s.dims[i] >= sl.start[i] ? s.dims[i] - sl.start[i] : 0;    // from the start on
        if (sl.start[i] > s.dims[i] || (sl.count[i] && (!room || sl.count[i] - 1 > (room - 1) / sl.stride[i]))) {
            fail("selection exceeds the extent in dimension %d", i);
        }
    }
    s.sel = SEL_HYPER;
    s.slabs.push_back(sl);
    return s;
}
static Shape memFor(const Shape& fs) {
    Shape m;
    m.cls = 2;
    m.dims.push_back(fs.nselected());
    m.maxdims = m.dims;
    if (fs.rank() == 0) {
        m.cls = 1;
        m.dims.clear();
        m.maxdims.clear();
    }
    return m;
}

int nh5_read(nh5_t h, nh5_t memtype, const uint64_t* start, const uint64_t* count, const uint64_t* stride, void* buf) {
    NH5_TRY
    Ent* e = ent(h);
    TypeP mt = typeOf(memtype);
    if (e->kind == NH5_DATASET) {
        Shape fs = boxSel(e->ds->space, start, count, stride);
        e->ds->read(*mt, fs, memFor(fs), buf);
        return 0;
    }
    if (e->kind == NH5_ATTR) {
        Attr a;
        if (!findAttr(*e->attr->node, e->attr->name, a)) {
            fail("attribute vanished");
        }
        u64 n = a.shape.npoints();
        Conv c;
        c.f = e->file.get();
        c.srcfile = true;
        c.run(*a.type, a.data.data(), *mt, (u8*)buf, (size_t)n);
        return 0;
    }
    fail("not a dataset or attribute");
    NH5_CATCH("nh5_read", -1)
}

int nh5_write(nh5_t h, nh5_t memtype, const uint64_t* start, const uint64_t* count, const uint64_t* stride, const void* buf) {
    NH5_TRY
    Ent* e = ent(h, NH5_DATASET);
    TypeP mt = typeOf(memtype);
    Shape fs = boxSel(e->ds->space, start, count, stride);
    e->ds->write(*mt, fs, memFor(fs), buf);
    return 0;
    NH5_CATCH("nh5_write", -1)
}

int nh5_resize(nh5_t h, const uint64_t* dims) {
    NH5_TRY
    Ent* e = ent(h, NH5_DATASET);
    std::vector<u64> nd(dims, dims + e->ds->space.rank());
    e->ds->extend(nd);
    return 0;
    NH5_CATCH("nh5_resize", -1)
}

nh5_t nh5_create_virtual(nh5_t loc, const char* path, nh5_t type, int rank, const uint64_t* dims, const uint64_t* maxdims,
                         const void* fill, int nsources, const nh5_vsource* src) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(loc, f, n);
    TypeP t = typeOf(type);
    DCreate opt;
    opt.layout = 3;
    if (fill) {
        opt.fill.assign((const u8*)fill, (const u8*)fill + t->size);
        opt.filltype = t;
    }
    const Shape sp = shapeOf(rank, dims, maxdims);
    auto select = [](Shape & s, const uint64_t* start, const uint64_t* count, const uint64_t* stride) {
        if (!start && !count) {
            return;
        }
        Slab b;
        b.op = OP_SET;
        for (int i = 0; i < s.rank(); i++) {
            b.start.push_back(start ? start[i] : 0);
            b.count.push_back(count ? count[i] : (s.dims[i] > b.start[i] ? s.dims[i] - b.start[i] : 0));
            b.stride.push_back(stride ? stride[i] : 1);
            b.block.push_back(1);
            if (!b.stride[i]) {
                fail("a stride cannot be zero");
            }
        }
        s.sel = SEL_HYPER;
        s.slabs.assign(1, b);
    };
    for (int i = 0; i < nsources; i++) {
        const nh5_vsource& v = src[i];
        VMap m;
        m.file = v.file ? v.file : ".";
        m.dset = v.dataset;
        m.dst = sp;
        select(m.dst, v.start, v.count, v.stride);
        m.src.cls = v.src_rank ? 2 : 1;
        m.src.dims.assign(v.src_dims, v.src_dims + v.src_rank);
        select(m.src, v.src_start, v.src_count, v.src_stride);
        opt.vmaps.push_back(m);
    }
    std::string leaf;
    NodeP parent;
    mkgroups(f, n, path, true, leaf, parent);
    Link l;
    if (findLink(*parent, leaf, l)) {
        fail("'%s' already exists", path);
    }
    NodeP dn;
    createDataset(f, t, sp, opt, dn);
    l = Link();
    l.name = leaf;
    l.addr = dn->addr;
    addLink(*parent, l);
    return openNode(f->shared_from_this(), dn, path);
    NH5_CATCH("nh5_create_virtual", -1)
}

int nh5_layout(nh5_t h, uint64_t* chunk) {
    NH5_TRY
    Ent* e = ent(h, NH5_DATASET);
    if (chunk)
        for (size_t i = 0; i < e->ds->st.cdims.size(); i++) {
            chunk[i] = e->ds->st.cdims[i];
        }
    return e->node->jd && !e->node->jd->chunked ? 1 : e->ds->st.cls;
    NH5_CATCH("nh5_layout", -1)
}

int64_t nh5_storage_size(nh5_t h) {
    NH5_TRY
    return (int64_t)ent(h, NH5_DATASET)->ds->storageSize();
    NH5_CATCH("nh5_storage_size", -1)
}

int64_t nh5_nattrs(nh5_t node) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(node, f, n);
    return (int64_t)listAttrs(*n).size();
    NH5_CATCH("nh5_nattrs", -1)
}

int nh5_attr_name(nh5_t node, int64_t i, char* name, size_t cap) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(node, f, n);
    std::vector<Attr> v = listAttrs(*n);
    if (i < 0 || (size_t)i >= v.size()) {
        fail("attribute index out of range");
    }
    if (name && cap) {
        snprintf(name, cap, "%s", v[(size_t)i].name.c_str());
    }
    return (int)v[(size_t)i].name.size();
    NH5_CATCH("nh5_attr_name", -1)
}

nh5_t nh5_attr(nh5_t node, const char* name) {
    NH5_TRY
    File* f;
    NodeP n;
    Ent& e = locOf(node, f, n);
    Attr a;
    if (!findAttr(*n, name, a)) {
        fail("attribute '%s' not found", name);
    }
    Ent ae;
    ae.file = e.file;
    ae.attr.reset(new AttrRef());
    ae.attr->node = n;
    ae.attr->name = name;
    ae.path = e.path;
    return newId(NH5_ATTR, ae);
    NH5_CATCH("nh5_attr", -1)
}

int nh5_attr_write(nh5_t node, const char* name, nh5_t type, int rank, const uint64_t* dims, const void* buf) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(node, f, n);
    if (!f->rw) {
        fail("file is read-only");
    }
    TypeP mt = typeOf(type);
    Attr a;
    a.name = name;
    a.type = fileLayout(mt);
    if (mt->named != UNDEF && mt->nfile == f) {
        a.type = TypeP(new Type(*a.type));
        a.type->named = mt->named;
        a.type->nfile = f;
    } else if (a.type == mt) {
        a.type = clone(mt);
    }
    a.shape = shapeOf(rank, dims, nullptr);
    u64 np = a.shape.npoints();
    a.data.assign((size_t)(np * a.type->size), 0);
    Conv c;
    c.f = f;
    c.dstfile = true;
    c.run(*mt, (const u8*)buf, *a.type, a.data.data(), (size_t)np);
    a.cset = mt->cls == T_STRING ? mt->cset : 0;
    putAttr(*n, a);
    return 0;
    NH5_CATCH("nh5_attr_write", -1)
}

int nh5_attr_delete(nh5_t node, const char* name) {
    NH5_TRY
    File* f;
    NodeP n;
    locOf(node, f, n);
    if (!delAttr(*n, name)) {
        fail("attribute '%s' not found", name);
    }
    return 0;
    NH5_CATCH("nh5_attr_delete", -1)
}

int nh5_reclaim(nh5_t type, void* buf, uint64_t n) {
    NH5_TRY
    reclaim(*typeOf(type), (u8*)buf, (size_t)n);
    return 0;
    NH5_CATCH("nh5_reclaim", -1)
}
void nh5_free(void* p) {
    free(p);
}
void nh5_set_threads(int n) {
    g_nthreads = n;
}
void nh5_set_cache(uint64_t bytes) {
    g_cachebytes = bytes;
}
int nh5_register_filter(int id, const char* name, nh5_filter_fn fn) {
    NH5_TRY
    registerFilter((u16)id, name, (FilterFn)fn);
    return 0;
    NH5_CATCH("nh5_register_filter", -1)
}

} // extern "C"
