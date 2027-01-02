/*
 * NeoH5 - HDF5-compatible API on top of the NeoH5 core
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#include "handles.hpp"
#include "jdata.hpp"
#include "../include/neoh5_hdf5.h"
#include <cstdlib>
#include <algorithm>
#include <set>
#include <thread>

using namespace nh5;

/* ================================================================ errors */
static herr_t defaultPrinter(hid_t, void*);
static H5E_auto2_t g_efunc = defaultPrinter;
static void* g_edata = nullptr;
struct ErrRec {
    std::string func, desc;
};
static thread_local std::vector<ErrRec> g_estack;

static void h5err(const char* fn, const std::exception& e) {
    std::string f = fn;
    if (f.compare(0, 6, "neoh5_") == 0) {
        f = f.substr(6);
    }
    g_err = f + ": " + e.what();
    g_estack.clear();
    ErrRec r = {f, e.what()};
    g_estack.push_back(r);
    if (g_efunc) {
        g_efunc(H5E_DEFAULT, g_edata);
    }
}
#define H5_TRY try {
#define H5_END(bad) } catch (std::exception& e) { h5err(__func__, e); return bad; }

static herr_t defaultPrinter(hid_t, void*) {
    H5Eprint2(H5E_DEFAULT, stderr);
    return 0;
}

/* ================================================================ helpers */
/* the file that an object belongs to */
static File* fileOf(hid_t id) {
    File* f = ent(id)->file.get();
    if (!f) {
        fail("the object is not in a file");
    }
    return f;
}
static Shape& space(hid_t id) {
    return *ent(id, NH5_SHAPE)->shape;
}
static hid_t newSpace(const Shape& s) {
    Ent e;
    e.shape.reset(new Shape(s));
    return newId(NH5_SHAPE, e);
}
static hid_t newType(const TypeP& t) {
    Ent e;
    e.type = t;
    return newId(NH5_TYPE, e);
}
/* the type of a dataset or an attribute, which is an object of the file if it has a name there */
static hid_t storedTypeId(const TypeP& t) {
    t->locked = t->named != UNDEF;
    const hid_t id = newType(t);
    if (t->locked && t->nfile) {
        File* f = (File*)t->nfile;
        ent(id)->file = f->shared_from_this();
        ent(id)->node = f->node(t->named);
    }
    return id;
}

static TypeP mutableType(hid_t id) {
    TypeP t = typeOf(id);
    if (t->locked) {
        fail("datatype is read-only (copy it first)");
    }
    return t;
}

/* property lists: class ids (9<<40|k), default lists (10<<40|k), user lists */
static bool sameList(const PList& a, const PList& b) {
    const DCreate& x = a.dc, &y = b.dc;
    bool eq = a.chunk == b.chunk && a.userblock == b.userblock && a.libver_lo == b.libver_lo && a.libver_hi == b.libver_hi
              && a.mkparents == b.mkparents && a.cset == b.cset && a.linkorder == b.linkorder && a.track_times == b.track_times
              && a.fclose == b.fclose && a.symk_i == b.symk_i && a.symk_l == b.symk_l && a.istorek == b.istorek
              && a.copyflags == b.copyflags && a.rdcc_nslots == b.rdcc_nslots && a.rdcc_nbytes == b.rdcc_nbytes
              && a.rdcc_w0 == b.rdcc_w0 && a.sieve == b.sieve && a.buffer == b.buffer && a.align_th == b.align_th && a.align == b.align
              && a.driver == b.driver && a.core_inc == b.core_inc && a.core_backing == b.core_backing
              && a.maxcompact == b.maxcompact && a.mindense == b.mindense && a.amaxcompact == b.amaxcompact
              && a.amindense == b.amindense && a.vview == b.vview && a.vgap == b.vgap && a.vprefix == b.vprefix;
    eq = eq && x.layout == y.layout && x.fill == y.fill && x.nofill == y.nofill && !x.filltype == !y.filltype
         && (!x.filltype || same(*x.filltype, *y.filltype)) && x.alloct == y.alloct && x.fillt == y.fillt
         && x.attrorder == y.attrorder && x.filters.size() == y.filters.size() && x.vmaps.size() == y.vmaps.size();
    for (size_t i = 0; eq && i < x.filters.size(); i++) {
        eq = x.filters[i].id == y.filters[i].id && x.filters[i].flags == y.filters[i].flags && x.filters[i].cd == y.filters[i].cd;
    }
    for (size_t i = 0; eq && i < x.vmaps.size(); i++) {
        const VMap& m = x.vmaps[i], &n = y.vmaps[i];
        eq = m.file == n.file && m.dset == n.dset && encodeSel(m.src, true) == encodeSel(n.src, true)
             && encodeSel(m.dst, true) == encodeSel(n.dst, true);
    }
    return eq;
}

static int attrOrderOf(const Node& n) {
    return n.ver > 1 ? (n.oflags >> 2) & 3 : 0;
}

static int pclassOf(hid_t id) {
    if ((id >> 40) == 9 || (id >> 40) == 10) {
        int k = (int)(id & 0xffff);
        if ((id >> 40) == 10 && (id & 0xffffffffffLL) > 0xffff) {
            return ent(id, NH5_PROPS)->pl->cls;
        }
        return k;
    }
    fail("not a property list class");
}
static const PList& dflt() {
    static PList p;
    return p;
}
static const PList& plOf(hid_t id) {
    if (id == H5P_DEFAULT || (((id >> 40) == 10) && (id & 0xffffffffffLL) <= 0xffff)) {
        return dflt();
    }
    return *ent(id, NH5_PROPS)->pl;
}
static PList& plMut(hid_t id) {
    if (id == H5P_DEFAULT) {
        fail("cannot modify the default property list");
    }
    return *ent(id, NH5_PROPS)->pl;
}
static hid_t newPL(int cls, const PList* from = nullptr) {
    Ent e;
    e.pl.reset(from ? new PList(*from) : new PList());
    e.pl->cls = cls;
    return newId(NH5_PROPS, e);
}

static Shape extentOf(const Shape& s) {
    Shape r = s;
    r.selectAll();
    r.offset.clear();
    return r;
}

/* sort links/attrs by the requested index and order */
template<class T, class K> static void order(std::vector<T>& v, H5_index_t idx, H5_iter_order_t ord, K corder) {
    if (idx == H5_INDEX_CRT_ORDER) {
        std::stable_sort(v.begin(), v.end(), [&](const T & a, const T & b) {
            return corder(a) < corder(b);
        });
    }
    if (ord == H5_ITER_DEC) {
        std::reverse(v.begin(), v.end());
    }
}
static std::vector<Link> linksOrdered(Node& g, H5_index_t idx, H5_iter_order_t ord) {
    std::vector<Link> v = listLinks(g);
    if (idx == H5_INDEX_CRT_ORDER || ord == H5_ITER_NATIVE) {
        if (idx == H5_INDEX_CRT_ORDER) {
            bool any = false;
            for (size_t i = 0; i < v.size(); i++) {
                any |= v[i].corder >= 0;
            }
            if (!any) {
                fail("creation order is not tracked for this group");
            }
        }
    }
    order(v, idx, ord, [](const Link & l) {
        return l.corder;
    });
    return v;
}
static std::vector<Attr> attrsOrdered(Node& o, H5_index_t idx, H5_iter_order_t ord) {
    std::vector<Attr> v = listAttrs(o);
    if (idx == H5_INDEX_NAME) {
        std::stable_sort(v.begin(), v.end(), [](const Attr & a, const Attr & b) {
            return a.name < b.name;
        });
    }
    order(v, idx, ord, [](const Attr & a) {
        return a.corder;
    });
    return v;
}

static NodeP nodeAt(hid_t loc, const char* name, File*& f, Ent*& e) {
    NodeP n;
    e = &locOf(loc, f, n);
    if (!name || !*name || !strcmp(name, ".")) {
        return n;
    }
    n = walk(f, n, name);
    f = n->f;                 // another file after an external link
    return n;
}

static H5O_type_t otype(Node& n) {
    switch (n.kind()) {
        case N_GROUP:
            return H5O_TYPE_GROUP;
        case N_DATASET:
            return H5O_TYPE_DATASET;
        case N_TYPE:
            return H5O_TYPE_NAMED_DATATYPE;
        default:
            return H5O_TYPE_UNKNOWN;
    }
}

static unsigned long fileno(File* f) {
    return (unsigned long)(((uintptr_t)f >> 4) & 0x7fffffff);
}

static void objinfo(File* f, Node& n, H5O_info_t* oi) {
    memset(oi, 0, sizeof(*oi));
    oi->fileno = fileno(f);
    oi->addr = n.addr;
    oi->type = otype(n);
    oi->rc = n.refs();
    if (n.ver == 2 && (n.oflags & 0x20)) {
        oi->atime = n.times[0];
        oi->mtime = n.times[1];
        oi->ctime = n.times[2];
        oi->btime = n.times[3];
    } else if (Msg* m = n.find(M_MTIME)) {
        if (m->data.size() >= 8) {
            oi->mtime = oi->ctime = (time_t)getle(&m->data[4], 4);
        }
    }
    oi->num_attrs = listAttrs(n).size();
    oi->hdr.version = n.ver;
    oi->hdr.nmesgs = (unsigned)n.msgs.size();
    oi->hdr.nchunks = (unsigned)n.blocks.size();
    u64 tot = 0;
    for (size_t i = 0; i < n.blocks.size(); i++) {
        tot += n.blocks[i].second;
    }
    oi->hdr.space.total = tot;
    for (size_t i = 0; i < n.msgs.size(); i++) {
        oi->hdr.space.mesg += n.msgs[i].data.size();
        if (n.msgs[i].type < 64) {
            oi->hdr.mesg.present |= 1ull << n.msgs[i].type;
        }
    }
}

static void linkinfo(const Link& l, H5L_info_t* li) {
    memset(li, 0, sizeof(*li));
    li->type = (H5L_type_t)l.kind;
    li->corder_valid = l.corder >= 0;
    li->corder = l.corder < 0 ? 0 : l.corder;
    li->cset = (H5T_cset_t)l.cset;
    if (l.kind == 0) {
        li->u.address = l.addr;
    } else if (l.kind == 1) {
        li->u.val_size = l.target.size() + 1;
    } else {
        li->u.val_size = 1 + l.extfile.size() + 1 + l.target.size() + 1;
    }
}

/* find the parent group and leaf name of a path, for link-level operations */
static NodeP parentOf(hid_t loc, const char* path, std::string& leaf, File*& f, Ent*& e, bool create = false) {
    NodeP n, parent;
    e = &locOf(loc, f, n);
    mkgroups(f, n, path, create, leaf, parent);
    return parent;
}

static bool getLink(hid_t loc, const char* path, Link& l, File*& f) {
    std::string leaf;
    Ent* e;
    NodeP p = parentOf(loc, path, leaf, f, e);
    return findLink(*p, leaf, l);
}

/* path of an object found by address (breadth-first from the root) */
static std::string pathOf(File* f, u64 addr) {
    if (addr == f->root) {
        return "/";
    }
    std::vector<std::pair<NodeP, std::string> > q;
    std::set<u64> seen;
    q.push_back(std::make_pair(f->node(f->root), std::string("")));
    seen.insert(f->root);
    for (size_t i = 0; i < q.size(); i++) {
        if (q[i].first->kind() != N_GROUP) {
            continue;
        }
        std::vector<Link> v = listLinks(*q[i].first);
        for (size_t k = 0; k < v.size(); k++) {
            if (v[k].kind != 0) {
                continue;
            }
            std::string p = q[i].second + "/" + v[k].name;
            if (v[k].addr == addr) {
                return p;
            }
            if (!seen.count(v[k].addr)) {
                seen.insert(v[k].addr);
                q.push_back(std::make_pair(f->node(v[k].addr), p));
            }
        }
    }
    return "";
}

static ssize_t putName(const std::string& s, char* buf, size_t size) {
    if (buf && size) {
        size_t n = std::min(size - 1, s.size());
        memcpy(buf, s.data(), n);
        buf[n] = 0;
    }
    return (ssize_t)s.size();
}

/* ================================================================ H5 */
extern "C" {

herr_t H5open(void) {
    return 0;
}
herr_t H5close(void) {
    return 0;
}
herr_t H5dont_atexit(void) {
    return 0;
}
herr_t H5garbage_collect(void) {
    return 0;
}
herr_t H5set_free_list_limits(int, int, int, int, int, int) {
    return 0;
}
herr_t H5get_libversion(unsigned* a, unsigned* b, unsigned* c) {
    if (a) {
        *a = H5_VERS_MAJOR;
    }
    if (b) {
        *b = H5_VERS_MINOR;
    }
    if (c) {
        *c = H5_VERS_RELEASE;
    }
    return 0;
}
herr_t H5check_version(unsigned, unsigned, unsigned) {
    return 0;
}
herr_t H5is_library_threadsafe(hbool_t* ts) {
    if (ts) {
        *ts = false;
    }
    return 0;
}
herr_t H5free_memory(void* m) {
    free(m);
    return 0;
}
void* H5allocate_memory(size_t n, hbool_t clear) {
    return clear ? calloc(1, n ? n : 1) : malloc(n ? n : 1);
}
void* H5resize_memory(void* m, size_t n) {
    return realloc(m, n);
}

/* ================================================================ H5F */
hid_t H5Fcreate(const char* name, unsigned flags, hid_t fcpl, hid_t fapl) {
    H5_TRY
    (void)fapl;
    const PList& p = plOf(fcpl);
    Ent e;
    e.file = createFile(name, !(flags & H5F_ACC_TRUNC), p.userblock);
    e.intent = H5F_ACC_RDWR;
    e.path = "/";
    return newId(NH5_FILE, e);
    H5_END(-1)
}
hid_t H5Fopen(const char* name, unsigned flags, hid_t fapl) {
    H5_TRY
    (void)fapl;
    Ent e;
    e.file = openFile(name, (flags & H5F_ACC_RDWR) != 0);
    e.intent = e.file->rw ? H5F_ACC_RDWR : H5F_ACC_RDONLY;
    e.path = "/";
    return newId(NH5_FILE, e);
    H5_END(-1)
}
hid_t H5Freopen(hid_t fid) {
    H5_TRY
    Ent e = *ent(fid, NH5_FILE);
    e.refc = 1;
    return newId(NH5_FILE, e);
    H5_END(-1)
}
herr_t H5Fclose(hid_t fid) {
    H5_TRY
    ent(fid, NH5_FILE);
    release(fid);
    return 0;
    H5_END(-1)
}
herr_t H5Fflush(hid_t obj, H5F_scope_t) {
    H5_TRY
    File* f;
    NodeP n;
    locOf(obj, f, n);
    f->flush();
    return 0;
    H5_END(-1)
}
htri_t H5Fis_hdf5(const char* name) {
    H5_TRY
    FILE* fp = fopen(name, "rb");
    if (!fp) {
        fail("unable to open file '%s'", name);
    }
    fclose(fp);
    return isHDF5(name) ? 1 : 0;
    H5_END(-1)
}
htri_t H5Fis_accessible(const char* name, hid_t) {
    return H5Fis_hdf5(name);
}
ssize_t H5Fget_name(hid_t obj, char* name, size_t size) {
    H5_TRY
    return putName(fileOf(obj)->path, name, size);
    H5_END(-1)
}
herr_t H5Fget_filesize(hid_t fid, hsize_t* size) {
    H5_TRY
    File* f = fileOf(fid);
    *size = std::max<u64>(f->fileSize(), f->base + f->eof);
    return 0;
    H5_END(-1)
}
herr_t H5Fget_intent(hid_t fid, unsigned* intent) {
    H5_TRY
    *intent = ent(fid, NH5_FILE)->file->rw ? H5F_ACC_RDWR : H5F_ACC_RDONLY;
    return 0;
    H5_END(-1)
}
static bool typeMatch(int kind, unsigned types) {
    return (kind == NH5_FILE && (types & H5F_OBJ_FILE)) || (kind == NH5_DATASET && (types & H5F_OBJ_DATASET)) ||
           (kind == NH5_GROUP && (types & H5F_OBJ_GROUP)) || (kind == NH5_TYPE && (types & H5F_OBJ_DATATYPE)) ||
           (kind == NH5_ATTR && (types & H5F_OBJ_ATTR));
}
static std::vector<hid_t> objIds(hid_t fid, unsigned types) {
    File* f = nullptr;
    if (fid != (hid_t)H5F_OBJ_ALL) {
        f = fileOf(fid);
    }
    std::vector<hid_t> out;
    forEachId([&](nh5_t id, Ent & e) {
        if (!e.file || (f && e.file.get() != f)) {
            return;
        }
        if (e.kind == NH5_TYPE && (!e.type || e.type->named == UNDEF)) {
            return;
        }
        if (typeMatch(e.kind, types)) {
            out.push_back(id);
        }
    });
    return out;
}
ssize_t H5Fget_obj_count(hid_t fid, unsigned types) {
    H5_TRY
    return (ssize_t)objIds(fid, types).size();
    H5_END(-1)
}
ssize_t H5Fget_obj_ids(hid_t fid, unsigned types, size_t max, hid_t* list) {
    H5_TRY
    std::vector<hid_t> v = objIds(fid, types);
    size_t n = std::min(max, v.size());
    for (size_t i = 0; i < n; i++) {
        list[i] = v[i];
    }
    return (ssize_t)n;
    H5_END(-1)
}
hid_t H5Fget_access_plist(hid_t fid) {
    H5_TRY
    ent(fid, NH5_FILE);
    return newPL(4);
    H5_END(-1)
}
hid_t H5Fget_create_plist(hid_t fid) {
    H5_TRY
    File* f = ent(fid, NH5_FILE)->file.get();
    PList p;
    p.userblock = f->userblock;
    p.sizes_o = f->so;
    p.sizes_l = f->sl;
    p.symk_i = f->gnodeK;
    p.symk_l = f->gleafK;
    p.istorek = f->chunkK;
    return newPL(3, &p);
    H5_END(-1)
}
hssize_t H5Fget_freespace(hid_t fid) {
    H5_TRY
    ent(fid, NH5_FILE);
    return 0;
    H5_END(-1)
}
herr_t H5Fmount(hid_t, const char*, hid_t, hid_t) {
    H5_TRY
    fail("mounting files is not supported");
    H5_END(-1)
}
herr_t H5Funmount(hid_t, const char*) {
    H5_TRY
    fail("mounting files is not supported");
    H5_END(-1)
}
herr_t H5Fclear_elink_file_cache(hid_t id) {
    H5_TRY
    ent(id, NH5_FILE);
    return 0;
    H5_END(-1)
}
herr_t H5Fget_fileno(hid_t fid, unsigned long* no) {
    H5_TRY
    *no = fileno(fileOf(fid));
    return 0;
    H5_END(-1)
}

/* ================================================================ H5G */
static hid_t newGroup(hid_t loc, const char* name, bool parents, const PList* gcpl) {
    File* f;
    Ent* e;
    std::string leaf;
    NodeP parent;
    NodeP g;
    if (name) {
        parent = parentOf(loc, name, leaf, f, e, parents);
        Link d;
        if (findLink(*parent, leaf, d)) {
            fail("unable to create group: name '%s' already exists", name);
        }
    } else {
        NodeP n;
        e = &locOf(loc, f, n);
    }
    if (!f->rw) {
        fail("no write intent on file");
    }
    g = f->newNode(160);
    makeGroup(*g, gcpl ? gcpl->linkorder : 0);
    orderAttrs(*g, gcpl ? gcpl->dc.attrorder : 0);
    if (name) {
        Link l;
        l.name = leaf;
        l.addr = g->addr;
        addLink(*parent, l);
    }
    return openNode(e->file, g, name ? joinPath(e->path, name) : "");
}
hid_t H5Gcreate2(hid_t loc, const char* name, hid_t lcpl, hid_t gcpl, hid_t) {
    H5_TRY
    return newGroup(loc, name, plOf(lcpl).mkparents, &plOf(gcpl));
    H5_END(-1)
}
hid_t H5Gcreate1(hid_t loc, const char* name, size_t) {
    H5_TRY
    return newGroup(loc, name, false, nullptr);
    H5_END(-1)
}
hid_t H5Gcreate_anon(hid_t loc, hid_t gcpl, hid_t) {
    H5_TRY
    return newGroup(loc, nullptr, false, &plOf(gcpl));
    H5_END(-1)
}
hid_t H5Gopen2(hid_t loc, const char* name, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = nodeAt(loc, name, f, e);
    if (n->kind() != N_GROUP) {
        fail("'%s' is not a group", name);
    }
    return openNode(e->file, n, joinPath(e->path, name));
    H5_END(-1)
}
hid_t H5Gopen1(hid_t loc, const char* name) {
    return H5Gopen2(loc, name, H5P_DEFAULT);
}
herr_t H5Gclose(hid_t g) {
    H5_TRY
    ent(g, NH5_GROUP);
    release(g);
    return 0;
    H5_END(-1)
}
herr_t H5Gflush(hid_t g) {
    return H5Fflush(g, H5F_SCOPE_LOCAL);
}
herr_t H5Grefresh(hid_t id) {
    H5_TRY
    ent(id, NH5_GROUP);
    return 0;
    H5_END(-1)
}
hid_t H5Gget_create_plist(hid_t g) {
    H5_TRY
    Ent* e = ent(g, NH5_GROUP);
    PList p;
    if (Msg* m = e->node->find(M_LINFO)) {
        p.linkorder = m->data.size() > 1 ? m->data[1] & 3 : 0;
    }
    p.dc.attrorder = attrOrderOf(*e->node);
    return newPL(9, &p);
    H5_END(-1)
}
static void ginfo(Node& g, H5G_info_t* gi) {
    memset(gi, 0, sizeof(*gi));
    gi->storage_type = H5G_STORAGE_TYPE_COMPACT;
    if (g.find(M_STAB)) {
        gi->storage_type = H5G_STORAGE_TYPE_SYMBOL_TABLE;
    } else if (Msg* m = g.find(M_LINFO)) {
        Rd r(m->data.data(), m->data.size(), g.f->so, g.f->sl);
        r.u1();
        u8 fl = r.u1();
        if (fl & 1) {
            gi->max_corder = (int64_t)r.u8_();
        }
        if (r.addr() != UNDEF) {
            gi->storage_type = H5G_STORAGE_TYPE_DENSE;
        }
    }
    std::vector<Link> v = listLinks(g);
    gi->nlinks = v.size();
}
herr_t H5Gget_info(hid_t loc, H5G_info_t* gi) {
    H5_TRY
    File* f;
    NodeP n;
    locOf(loc, f, n);
    ginfo(*n, gi);
    return 0;
    H5_END(-1)
}
herr_t H5Gget_info_by_name(hid_t loc, const char* name, H5G_info_t* gi, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    ginfo(*nodeAt(loc, name, f, e), gi);
    return 0;
    H5_END(-1)
}
herr_t H5Gget_info_by_idx(hid_t loc, const char* gname, H5_index_t it, H5_iter_order_t ord, hsize_t n, H5G_info_t* gi, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP g = nodeAt(loc, gname, f, e);
    std::vector<Link> v = linksOrdered(*g, it, ord);
    if (n >= v.size()) {
        fail("index out of range");
    }
    ginfo(*walk(f, g, v[(size_t)n].name), gi);
    return 0;
    H5_END(-1)
}
herr_t H5Gget_num_objs(hid_t loc, hsize_t* num) {
    H5_TRY
    File* f;
    NodeP n;
    locOf(loc, f, n);
    *num = listLinks(*n).size();
    return 0;
    H5_END(-1)
}
ssize_t H5Gget_objname_by_idx(hid_t loc, hsize_t idx, char* name, size_t size) {
    H5_TRY
    File* f;
    NodeP n;
    locOf(loc, f, n);
    std::vector<Link> v = listLinks(*n);
    if (idx >= v.size()) {
        fail("index out of range");
    }
    return putName(v[(size_t)idx].name, name, size);
    H5_END(-1)
}
static H5G_obj_t gtype(File* f, const Link& l) {
    if (l.kind == 1) {
        return H5G_LINK;
    }
    if (l.kind != 0) {
        return H5G_UDLINK;
    }
    switch (f->node(l.addr)->kind()) {
        case N_GROUP:
            return H5G_GROUP;
        case N_DATASET:
            return H5G_DATASET;
        case N_TYPE:
            return H5G_TYPE;
        default:
            return H5G_UNKNOWN;
    }
}
H5G_obj_t H5Gget_objtype_by_idx(hid_t loc, hsize_t idx) {
    H5_TRY
    File* f;
    NodeP n;
    locOf(loc, f, n);
    std::vector<Link> v = listLinks(*n);
    if (idx >= v.size()) {
        fail("index out of range");
    }
    return gtype(f, v[(size_t)idx]);
    H5_END(H5G_UNKNOWN)
}
herr_t H5Gget_objinfo(hid_t loc, const char* name, hbool_t follow, H5G_stat_t* st) {
    H5_TRY
    File* f;
    Link l;
    bool islink = false;
    if (name && strcmp(name, ".") && strcmp(name, "/")) {
        if (!getLink(loc, name, l, f)) {
            fail("object '%s' not found", name);
        }
        islink = l.kind != 0;
    }
    if (st) {
        memset(st, 0, sizeof(*st));
    }
    if (islink && !follow) {
        if (st) {
            st->type = l.kind == 1 ? H5G_LINK : H5G_UDLINK;
            st->linklen = l.target.size() + 1;
        }
        return 0;
    }
    Ent* e;
    NodeP n = nodeAt(loc, name, f, e);
    if (st) {
        st->fileno[0] = fileno(f);
        st->objno[0] = (unsigned long)n->addr;
        st->nlink = n->refs();
        st->type = n->kind() == N_GROUP ? H5G_GROUP : n->kind() == N_DATASET ? H5G_DATASET : n->kind() == N_TYPE ? H5G_TYPE : H5G_UNKNOWN;
        st->ohdr.nmesgs = (unsigned)n->msgs.size();
        st->ohdr.nchunks = (unsigned)n->blocks.size();
    }
    return 0;
    H5_END(-1)
}
herr_t H5Giterate(hid_t loc, const char* name, int* idx, H5G_iterate_t op, void* data) {
    H5_TRY
    hid_t g = H5Gopen2(loc, name, H5P_DEFAULT);
    if (g < 0) {
        return -1;
    }
    File* f;
    NodeP n;
    locOf(g, f, n);
    std::vector<Link> v = listLinks(*n);
    int i = idx ? *idx : 0;
    herr_t r = 0;
    for (; i < (int)v.size(); i++) {
        r = op(g, v[i].name.c_str(), data);
        if (r) {
            i++;
            break;
        }
    }
    if (idx) {
        *idx = i;
    }
    release(g);
    return r;
    H5_END(-1)
}
herr_t H5Glink(hid_t loc, H5L_type_t type, const char* cur, const char* nw) {
    if (type == H5L_TYPE_HARD) {
        return H5Lcreate_hard(loc, cur, loc, nw, H5P_DEFAULT, H5P_DEFAULT);
    }
    return H5Lcreate_soft(cur, loc, nw, H5P_DEFAULT, H5P_DEFAULT);
}
herr_t H5Glink2(hid_t cloc, const char* cur, H5L_type_t type, hid_t nloc, const char* nw) {
    if (type == H5L_TYPE_HARD) {
        return H5Lcreate_hard(cloc, cur, nloc, nw, H5P_DEFAULT, H5P_DEFAULT);
    }
    return H5Lcreate_soft(cur, nloc, nw, H5P_DEFAULT, H5P_DEFAULT);
}
herr_t H5Gunlink(hid_t loc, const char* name) {
    return H5Ldelete(loc, name, H5P_DEFAULT);
}
herr_t H5Gmove(hid_t loc, const char* src, const char* dst) {
    return H5Lmove(loc, src, loc, dst, H5P_DEFAULT, H5P_DEFAULT);
}
herr_t H5Gmove2(hid_t sloc, const char* src, hid_t dloc, const char* dst) {
    return H5Lmove(sloc, src, dloc, dst, H5P_DEFAULT, H5P_DEFAULT);
}
herr_t H5Gget_linkval(hid_t loc, const char* name, size_t size, char* buf) {
    return H5Lget_val(loc, name, buf, size, H5P_DEFAULT);
}
herr_t H5Gset_comment(hid_t loc, const char* name, const char* c) {
    return H5Oset_comment_by_name(loc, name, c, H5P_DEFAULT);
}
int H5Gget_comment(hid_t loc, const char* name, size_t n, char* buf) {
    return (int)H5Oget_comment_by_name(loc, name, buf, n, H5P_DEFAULT);
}

/* ================================================================ H5D */
static DCreate dcOf(const PList& p) {
    DCreate d = p.dc;
    d.chunk = p.chunk;
    if (d.layout == 2 && d.chunk.empty()) {
        fail("chunked layout requires chunk dimensions");
    }
    return d;
}
static hid_t newDataset(hid_t loc, const char* name, hid_t tid, hid_t sid, hid_t lcpl, hid_t dcpl) {
    File* f;
    Ent* e;
    std::string leaf;
    NodeP parent;
    if (name) {
        parent = parentOf(loc, name, leaf, f, e, plOf(lcpl).mkparents);
        Link d;
        if (findLink(*parent, leaf, d)) {
            fail("unable to create dataset: name '%s' already exists", name);
        }
    } else {
        NodeP n;
        e = &locOf(loc, f, n);
    }
    if (!f->rw) {
        fail("no write intent on file");
    }
    TypeP t = typeOf(tid);
    Shape sp = extentOf(space(sid));
    DCreate opt = dcOf(plOf(dcpl));
    if (opt.layout != 2 && opt.layout != 3) {
        for (size_t d = 0; d < sp.maxdims.size(); d++)
            if (sp.maxdims[d] != sp.dims[d]) {
                fail("extendible datasets require a chunked layout");
            }
    }
    NodeP dn;
    DatasetP d = createDataset(f, t, sp, opt, dn);
    if (name) {
        Link l;
        l.name = leaf;
        l.addr = dn->addr;
        addLink(*parent, l);
    }
    d->refreshVirtual();            // the extent that its sources give it
    Ent de;
    de.file = f->shared_from_this();
    de.node = dn;
    de.ds = d;
    de.path = name ? joinPath(e->path, name) : "";
    return newId(NH5_DATASET, de);
}
hid_t H5Dcreate2(hid_t loc, const char* name, hid_t tid, hid_t sid, hid_t lcpl, hid_t dcpl, hid_t) {
    H5_TRY
    return newDataset(loc, name, tid, sid, lcpl, dcpl);
    H5_END(-1)
}
hid_t H5Dcreate1(hid_t loc, const char* name, hid_t tid, hid_t sid, hid_t dcpl) {
    H5_TRY
    return newDataset(loc, name, tid, sid, H5P_DEFAULT, dcpl);
    H5_END(-1)
}
hid_t H5Dcreate_anon(hid_t loc, hid_t tid, hid_t sid, hid_t dcpl, hid_t) {
    H5_TRY
    return newDataset(loc, nullptr, tid, sid, H5P_DEFAULT, dcpl);
    H5_END(-1)
}
hid_t H5Dopen2(hid_t loc, const char* name, hid_t dapl) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = nodeAt(loc, name, f, e);
    if (n->kind() != N_DATASET) {
        fail("'%s' is not a dataset", name);
    }
    const hid_t id = openNode(e->file, n, joinPath(e->path, name));
    Dataset& d = *ent(id, NH5_DATASET)->ds;
    if (dapl != H5P_DEFAULT && d.st.cls == H5D_VIRTUAL) {
        const PList& p = plOf(dapl);
        d.vview = p.vview;
        d.vgap = p.vgap;
        d.vprefix = p.vprefix;
        d.refreshVirtual();
    }
    return id;
    H5_END(-1)
}
hid_t H5Dopen1(hid_t loc, const char* name) {
    return H5Dopen2(loc, name, H5P_DEFAULT);
}
herr_t H5Dclose(hid_t d) {
    H5_TRY
    ent(d, NH5_DATASET);
    release(d);
    return 0;
    H5_END(-1)
}
static void spaces(Dataset& d, hid_t ms, hid_t fs, Shape& m, Shape& f) {
    if (fs == H5S_ALL) {
        f = extentOf(d.space);
    } else {
        f = space(fs);
        if (f.dims != d.space.dims) {
            Shape t = f;
            if (t.rank() != d.space.rank()) {
                fail("file dataspace rank does not match the dataset");
            }
            t.dims = d.space.dims;
            f = t;
        }
    }
    m = ms == H5S_ALL ? f : space(ms);
}
herr_t H5Dread(hid_t did, hid_t mt, hid_t ms, hid_t fs, hid_t, void* buf) {
    H5_TRY
    Ent* e = ent(did, NH5_DATASET);
    Shape m, f;
    spaces(*e->ds, ms, fs, m, f);
    e->ds->read(*typeOf(mt), f, m, buf);
    return 0;
    H5_END(-1)
}
herr_t H5Dwrite(hid_t did, hid_t mt, hid_t ms, hid_t fs, hid_t, const void* buf) {
    H5_TRY
    Ent* e = ent(did, NH5_DATASET);
    Shape m, f;
    spaces(*e->ds, ms, fs, m, f);
    e->ds->write(*typeOf(mt), f, m, buf);
    return 0;
    H5_END(-1)
}
hid_t H5Dget_space(hid_t did) {
    H5_TRY
    return newSpace(extentOf(ent(did, NH5_DATASET)->ds->space));
    H5_END(-1)
}
herr_t H5Dget_space_status(hid_t did, H5D_space_status_t* st) {
    H5_TRY
    Dataset& d = *ent(did, NH5_DATASET)->ds;
    if (d.st.cls == 0) {
        *st = H5D_SPACE_STATUS_ALLOCATED;
    } else if (d.st.cls == 1) {
        *st = d.st.addr == UNDEF ? H5D_SPACE_STATUS_NOT_ALLOCATED : H5D_SPACE_STATUS_ALLOCATED;
    } else {
        d.loadChunks();
        d.syncChunks();
        u64 total = 1;
        for (int i = 0; i < d.space.rank(); i++) {
            total *= (d.space.dims[i] + d.st.cdims[i] - 1) / d.st.cdims[i];
        }
        *st = d.chunks.empty() ? H5D_SPACE_STATUS_NOT_ALLOCATED : (d.chunks.size() >= total ? H5D_SPACE_STATUS_ALLOCATED : H5D_SPACE_STATUS_PART_ALLOCATED);
    }
    return 0;
    H5_END(-1)
}
hid_t H5Dget_type(hid_t did) {
    H5_TRY
    Ent* e = ent(did, NH5_DATASET);
    TypeP t = mtypeOfFile(e->ds->ftype);
    t->named = e->ds->ftype->named;
    t->nfile = e->ds->ftype->nfile;
    return storedTypeId(t);
    H5_END(-1)
}
hid_t H5Dget_create_plist(hid_t did) {
    H5_TRY
    Dataset& d = *ent(did, NH5_DATASET)->ds;
    PList p;
    p.dc.layout = d.st.cls;
    p.chunk = d.st.cdims;
    if (d.node->jd && !d.node->jd->chunked) {
        p.dc.layout = 1;
        p.chunk.clear();
    }
    p.dc.filters = d.filters;
    p.dc.vmaps = d.vmaps;
    p.dc.alloct = d.alloct;
    p.dc.fillt = d.fillt;
    p.dc.nofill = d.fillundef;
    p.dc.attrorder = attrOrderOf(*d.node);
    if (d.fillset) {
        p.dc.fill = d.fill.empty() ? Bytes(d.ftype->size, 0) : d.fill;
        p.dc.filltype = d.ftype;
    }
    return newPL(5, &p);
    H5_END(-1)
}
hid_t H5Dget_access_plist(hid_t did) {
    H5_TRY
    ent(did, NH5_DATASET);
    PList p;
    p.vview = ent(did)->ds->vview;
    p.vgap = ent(did)->ds->vgap;
    p.vprefix = ent(did)->ds->vprefix;
    return newPL(6, &p);
    H5_END(-1)
}
hsize_t H5Dget_storage_size(hid_t did) {
    H5_TRY
    return ent(did, NH5_DATASET)->ds->storageSize();
    H5_END(0)
}
haddr_t H5Dget_offset(hid_t did) {
    H5_TRY
    Dataset& d = *ent(did, NH5_DATASET)->ds;
    return d.st.cls == 1 ? d.st.addr : HADDR_UNDEF;
    H5_END(HADDR_UNDEF)
}
herr_t H5Dset_extent(hid_t did, const hsize_t size[]) {
    H5_TRY
    Dataset& d = *ent(did, NH5_DATASET)->ds;
    d.extend(std::vector<u64>(size, size + d.space.rank()));
    return 0;
    H5_END(-1)
}
herr_t H5Dextend(hid_t did, const hsize_t size[]) {
    H5_TRY
    Dataset& d = *ent(did, NH5_DATASET)->ds;
    std::vector<u64> nd(size, size + d.space.rank());
    for (size_t i = 0; i < nd.size(); i++) {
        nd[i] = std::max(nd[i], d.space.dims[i]);
    }
    d.extend(nd);
    return 0;
    H5_END(-1)
}
static void eachSelected(const Shape& s, size_t esz, const std::function<void(u64 off, u64 n)>& fn) {
    int r = s.rank();
    (void)esz;
    s.rows([&](const u64 * c, u64 l) {
        u64 o = 0;
        for (int d = 0; d < r; d++) {
            o = o * s.dims[d] + c[d];
        }
        fn(o, l);
    });
}
herr_t H5Dvlen_reclaim(hid_t tid, hid_t sid, hid_t, void* buf) {
    H5_TRY
    TypeP t = typeOf(tid);
    eachSelected(space(sid), t->size, [&](u64 o, u64 n) {
        reclaim(*t, (u8*)buf + o * t->size, (size_t)n);
    });
    return 0;
    H5_END(-1)
}
herr_t H5Treclaim(hid_t tid, hid_t sid, hid_t p, void* buf) {
    return H5Dvlen_reclaim(tid, sid, p, buf);
}
static u64 vlenBytes(const Type& t, const u8* p) {
    if (t.cls == T_STRING && t.vstr) {
        const char* s;
        memcpy(&s, p, sizeof(s));
        return s ? strlen(s) + 1 : 0;
    }
    if (t.cls == T_VLEN) {
        hvl_t h;
        memcpy(&h, p, sizeof(h));
        u64 n = h.len * t.base->size;
        for (size_t i = 0; i < h.len; i++) {
            n += vlenBytes(*t.base, (const u8*)h.p + i * t.base->size);
        }
        return n;
    }
    if (t.cls == T_COMPOUND) {
        u64 n = 0;
        for (size_t i = 0; i < t.fields.size(); i++) {
            n += vlenBytes(*t.fields[i].type, p + t.fields[i].off);
        }
        return n;
    }
    if (t.cls == T_ARRAY) {
        u64 n = 0, m = t.size / t.base->size;
        for (u64 i = 0; i < m; i++) {
            n += vlenBytes(*t.base, p + i * t.base->size);
        }
        return n;
    }
    return 0;
}
herr_t H5Dvlen_get_buf_size(hid_t did, hid_t tid, hid_t sid, hsize_t* size) {
    H5_TRY
    Dataset& d = *ent(did, NH5_DATASET)->ds;
    TypeP t = typeOf(tid);
    Shape f = space(sid);
    u64 n = f.nselected();
    Shape m;
    m.cls = 2;
    m.dims.push_back(n);
    m.maxdims = m.dims;
    Bytes b((size_t)(n * t->size), 0);
    d.read(*t, f, m, b.data());
    u64 tot = 0;
    for (u64 i = 0; i < n; i++) {
        tot += vlenBytes(*t, &b[(size_t)(i * t->size)]);
    }
    reclaim(*t, b.data(), (size_t)n);
    *size = tot;
    return 0;
    H5_END(-1)
}
herr_t H5Dfill(const void* fill, hid_t ftid, void* buf, hid_t btid, hid_t sid) {
    H5_TRY
    TypeP bt = typeOf(btid);
    Bytes v(bt->size, 0);
    if (fill) {
        Conv c;
        c.run(*typeOf(ftid), (const u8*)fill, *bt, v.data(), 1);
    }
    eachSelected(space(sid), bt->size, [&](u64 o, u64 n) {
        for (u64 i = 0; i < n; i++) {
            memcpy((u8*)buf + (o + i) * bt->size, v.data(), bt->size);
        }
    });
    return 0;
    H5_END(-1)
}
herr_t H5Diterate(void* buf, hid_t tid, hid_t sid, H5D_operator_t op, void* data) {
    H5_TRY
    TypeP t = typeOf(tid);
    Shape& s = space(sid);
    int r = s.rank();
    herr_t ret = 0;
    std::vector<hsize_t> pt(r);
    s.rows([&](const u64 * c, u64 l) {
        if (ret) {
            return;
        }
        for (u64 i = 0; i < l && !ret; i++) {
            u64 o = 0;
            for (int d = 0; d < r; d++) {
                pt[d] = c[d] + (d == r - 1 ? i : 0);
                o = o * s.dims[d] + pt[d];
            }
            ret = op((u8*)buf + o * t->size, tid, (unsigned)r, pt.data(), data);
        }
    });
    return ret;
    H5_END(-1)
}
herr_t H5Dflush(hid_t did) {
    H5_TRY
    Ent* e = ent(did, NH5_DATASET);
    e->ds->flush();
    e->file->flush();
    return 0;
    H5_END(-1)
}
herr_t H5Drefresh(hid_t id) {
    H5_TRY
    ent(id, NH5_DATASET);
    return 0;
    H5_END(-1)
}
static std::vector<std::pair<std::vector<u64>, Chunk> > chunkList(Dataset& d) {
    if (d.st.cls != 2 || (d.node->jd && !d.node->jd->chunked)) {
        fail("dataset is not chunked");
    }
    d.loadChunks();
    d.syncChunks();
    std::vector<std::pair<std::vector<u64>, Chunk> > v(d.chunks.begin(), d.chunks.end());
    return v;
}
static bool inDocument(const Dataset& d) {
    return d.node->jd || d.node->f->jw;
}
/* A JData document clips the chunks at the edges, and has its own compression. This says of a chunk
 * what HDF5 would: uncompressed chunks are whole. */
static void chunkFacts(Dataset& d, const Chunk& c, unsigned* mask, haddr_t* addr, hsize_t* size) {
    const bool doc = inDocument(d);
    if (mask) {
        *mask = doc ? 0 : c.mask;
    }
    if (addr) {
        *addr = c.addr;
    }
    if (size) {
        *size = doc && d.filters.empty() ? d.chunkBytes() : c.size;
    }
}
/* the part of a chunk in the dataset, and where it is in a buffer with the whole chunk */
static bool chunkPart(const Dataset& d, const std::vector<u64>& sc, Shape& fs, Shape& ms) {
    Slab a, b;
    a.op = b.op = OP_SET;
    for (size_t i = 0; i < sc.size(); i++) {
        const u64 lo = sc[i] * d.st.cdims[i];
        if (lo >= d.space.dims[i]) {
            return false;
        }
        a.start.push_back(lo);
        b.start.push_back(0);
        a.count.push_back(std::min(d.st.cdims[i], d.space.dims[i] - lo));
        a.stride.push_back(1);
        a.block.push_back(1);
    }
    b.count = a.count;
    b.stride = a.stride;
    b.block = a.block;
    fs = extentOf(d.space);
    ms.dims = ms.maxdims = d.st.cdims;
    fs.sel = ms.sel = SEL_HYPER;
    fs.slabs.assign(1, a);
    ms.slabs.assign(1, b);
    return true;
}
herr_t H5Dget_num_chunks(hid_t did, hid_t, hsize_t* n) {
    H5_TRY
    *n = chunkList(*ent(did, NH5_DATASET)->ds).size();
    return 0;
    H5_END(-1)
}
herr_t H5Dget_chunk_info(hid_t did, hid_t, hsize_t idx, hsize_t* off, unsigned* mask, haddr_t* addr, hsize_t* size) {
    H5_TRY
    Dataset& d = *ent(did, NH5_DATASET)->ds;
    std::vector<std::pair<std::vector<u64>, Chunk> > v = chunkList(d);
    if (idx >= v.size()) {
        fail("chunk index out of range");
    }
    const std::pair<std::vector<u64>, Chunk>& c = v[(size_t)idx];
    if (off)
        for (size_t i = 0; i < c.first.size(); i++) {
            off[i] = c.first[i] * d.st.cdims[i];
        }
    chunkFacts(d, c.second, mask, addr, size);
    return 0;
    H5_END(-1)
}
static std::vector<u64> scaledOf(Dataset& d, const hsize_t* off) {
    std::vector<u64> sc(d.space.rank());
    for (size_t i = 0; i < sc.size(); i++) {
        if (off[i] % d.st.cdims[i]) {
            fail("offset is not on a chunk boundary");
        }
        sc[i] = off[i] / d.st.cdims[i];
    }
    return sc;
}
herr_t H5Dget_chunk_info_by_coord(hid_t did, const hsize_t* off, unsigned* mask, haddr_t* addr, hsize_t* size) {
    H5_TRY
    Dataset& d = *ent(did, NH5_DATASET)->ds;
    chunkList(d);
    auto it = d.chunks.find(scaledOf(d, off));
    if (it == d.chunks.end()) {
        if (addr) {
            *addr = HADDR_UNDEF;
        }
        if (size) {
            *size = 0;
        }
        return 0;
    }
    chunkFacts(d, it->second, mask, addr, size);
    return 0;
    H5_END(-1)
}
herr_t H5Dget_chunk_storage_size(hid_t did, const hsize_t* off, hsize_t* nb) {
    H5_TRY
    haddr_t a;
    unsigned m;
    const std::vector<u64>& dims = ent(did, NH5_DATASET)->ds->space.dims;
    for (size_t d = 0; d < dims.size(); d++) {
        if (off[d] >= dims[d]) {
            fail("the chunk is outside the dataset");
        }
    }
    if (H5Dget_chunk_info_by_coord(did, off, &m, &a, nb) < 0) {
        return -1;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Dread_chunk(hid_t did, hid_t, const hsize_t* off, uint32_t* filters, void* buf) {
    H5_TRY
    Ent* e = ent(did, NH5_DATASET);
    Dataset& d = *e->ds;
    chunkList(d);
    auto it = d.chunks.find(scaledOf(d, off));
    if (it == d.chunks.end()) {
        fail("chunk is not allocated");
    }
    if (inDocument(d)) {
        Shape fs, ms;
        if (!d.filters.empty() || d.ftype->hasvlen() || !chunkPart(d, it->first, fs, ms)) {
            fail("the compressed chunks of a JData file are not stored as in HDF5");
        }
        const size_t es = d.ftype->size, n = (size_t)d.chunkBytes();
        memset(buf, 0, n);
        for (size_t i = 0; d.fill.size() == es && i < n; i += es) {      // beyond the edges
            memcpy((u8*)buf + i, d.fill.data(), es);
        }
        d.read(*d.ftype, fs, ms, buf);
        if (filters) {
            *filters = 0;
        }
        return 0;
    }
    e->file->read(it->second.addr, buf, (size_t)it->second.size);
    if (filters) {
        *filters = it->second.mask;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Dwrite_chunk(hid_t did, hid_t, uint32_t filters, const hsize_t* off, size_t n, const void* buf) {
    H5_TRY
    Ent* e = ent(did, NH5_DATASET);
    Dataset& d = *e->ds;
    chunkList(d);
    if (!e->file->rw) {
        fail("file is read-only");
    }
    std::vector<u64> sc = scaledOf(d, off);
    if (inDocument(d)) {
        Shape fs, ms;
        if (!d.filters.empty() || d.ftype->hasvlen()) {
            fail("the compressed chunks of a JData file are not stored as in HDF5");
        }
        if (n != d.chunkBytes() || !chunkPart(d, sc, fs, ms)) {
            fail("the chunk has the wrong size or place");
        }
        d.write(*d.ftype, fs, ms, buf);
        return 0;
    }
    Chunk c;
    auto it = d.chunks.find(sc);
    if (it != d.chunks.end() && it->second.size >= n && d.st.idx != 1) {
        c = it->second;
    } else {
        if (it != d.chunks.end() && it->second.addr != UNDEF) {
            e->file->release(it->second.addr, it->second.size);
        }
        c.addr = e->file->alloc(n);
    }
    d.dropChunk(sc);
    c.size = n;
    c.mask = filters;
    e->file->write(c.addr, buf, n);
    d.chunks[sc] = c;
    d.idirty = true;
    return 0;
    H5_END(-1)
}

/* ================================================================ H5S */
hid_t H5Screate(H5S_class_t type) {
    H5_TRY
    Shape s;
    if (type == H5S_SCALAR) {
        s.cls = 1;
    } else if (type == H5S_NULL) {
        s.cls = 0;
        s.sel = SEL_NONE;
    } else if (type == H5S_SIMPLE) {
        s.cls = 2;
    } else {
        fail("invalid dataspace class");
    }
    return newSpace(s);
    H5_END(-1)
}
hid_t H5Screate_simple(int rank, const hsize_t dims[], const hsize_t maxdims[]) {
    H5_TRY
    if (rank < 0 || rank > 32) {
        fail("invalid rank");
    }
    Shape s;
    s.cls = rank ? 2 : 1;
    for (int i = 0; i < rank; i++) {
        s.dims.push_back(dims[i]);
        s.maxdims.push_back(maxdims ? maxdims[i] : dims[i]);
        if (s.maxdims[i] != H5S_UNLIMITED && s.maxdims[i] < dims[i]) {
            fail("maximum dimension is smaller than the current dimension");
        }
    }
    return newSpace(s);
    H5_END(-1)
}
herr_t H5Sclose(hid_t sid) {
    H5_TRY
    ent(sid, NH5_SHAPE);
    release(sid);
    return 0;
    H5_END(-1)
}
hid_t H5Scopy(hid_t sid) {
    H5_TRY
    return newSpace(space(sid));
    H5_END(-1)
}
herr_t H5Sset_extent_simple(hid_t sid, int rank, const hsize_t dims[], const hsize_t mx[]) {
    H5_TRY
    Shape& s = space(sid);
    s.cls = rank ? 2 : 1;
    s.dims.assign(dims, dims + rank);
    s.maxdims = mx ? std::vector<u64>(mx, mx + rank) : s.dims;
    s.selectAll();
    s.offset.clear();
    return 0;
    H5_END(-1)
}
herr_t H5Sset_extent_none(hid_t sid) {
    H5_TRY
    Shape& s = space(sid);
    s.cls = 0;
    s.dims.clear();
    s.maxdims.clear();
    s.selectNone();
    return 0;
    H5_END(-1)
}
herr_t H5Sextent_copy(hid_t dst, hid_t src) {
    H5_TRY
    Shape& d = space(dst);
    Shape& s = space(src);
    d.cls = s.cls;
    d.dims = s.dims;
    d.maxdims = s.maxdims;
    d.selectAll();
    return 0;
    H5_END(-1)
}
htri_t H5Sextent_equal(hid_t a, hid_t b) {
    H5_TRY
    Shape& x = space(a);
    Shape& y = space(b);
    return x.cls == y.cls && x.dims == y.dims && x.maxdims == y.maxdims;
    H5_END(-1)
}
int H5Sget_simple_extent_ndims(hid_t sid) {
    H5_TRY
    return space(sid).rank();
    H5_END(-1)
}
int H5Sget_simple_extent_dims(hid_t sid, hsize_t dims[], hsize_t mx[]) {
    H5_TRY
    Shape& s = space(sid);
    for (int i = 0; i < s.rank(); i++) {
        if (dims) {
            dims[i] = s.dims[i];
        }
        if (mx) {
            mx[i] = i < (int)s.maxdims.size() ? s.maxdims[i] : s.dims[i];
        }
    }
    return s.rank();
    H5_END(-1)
}
hssize_t H5Sget_simple_extent_npoints(hid_t sid) {
    H5_TRY
    return (hssize_t)space(sid).npoints();
    H5_END(-1)
}
H5S_class_t H5Sget_simple_extent_type(hid_t sid) {
    H5_TRY
    int c = space(sid).cls;
    return c == 0 ? H5S_NULL : (c == 1 ? H5S_SCALAR : H5S_SIMPLE);
    H5_END(H5S_NO_CLASS)
}
htri_t H5Sis_simple(hid_t sid) {
    H5_TRY
    return space(sid).cls != 0;
    H5_END(-1)
}
herr_t H5Soffset_simple(hid_t sid, const hssize_t* off) {
    H5_TRY
    Shape& s = space(sid);
    s.offset.assign(off, off + s.rank());
    return 0;
    H5_END(-1)
}
herr_t H5Sselect_all(hid_t sid) {
    H5_TRY
    Shape& s = space(sid);
    if (s.cls == 0) {
        s.selectNone();
    } else {
        s.selectAll();
    }
    return 0;
    H5_END(-1)
}
herr_t H5Sselect_none(hid_t sid) {
    H5_TRY
    space(sid).selectNone();
    return 0;
    H5_END(-1)
}
htri_t H5Sselect_valid(hid_t sid) {
    H5_TRY
    Shape& s = space(sid);
    if (s.sel == SEL_ALL || s.sel == SEL_NONE) {
        return 1;
    }
    std::vector<u64> lo, hi;
    if (!s.bounds(lo, hi)) {
        return 1;
    }
    for (int i = 0; i < s.rank(); i++)
        if (hi[i] >= s.dims[i]) {
            return 0;
        }
    return 1;
    H5_END(-1)
}
static void selectSlab(Shape& s, H5S_seloper_t op, const hsize_t start[], const hsize_t stride[], const hsize_t count[], const hsize_t block[]) {
    int r = s.rank();
    if (s.cls != 2) {
        fail("hyperslabs need a simple dataspace");
    }
    Slab sl;
    sl.op = op;
    for (int i = 0; i < r; i++) {
        sl.start.push_back(start[i]);
        sl.stride.push_back(stride ? stride[i] : 1);
        sl.count.push_back(count[i]);
        sl.block.push_back(block ? block[i] : 1);
        if (sl.stride[i] == 0) {
            fail("hyperslab stride cannot be zero");
        }
        if (sl.count[i] > 1 && sl.stride[i] < sl.block[i]) {
            fail("hyperslab blocks overlap");
        }
    }
    if (op == H5S_SELECT_SET || (op == H5S_SELECT_AND && s.sel == SEL_ALL)) {
        for (int i = 0; i < r; i++) {
            if (!sl.count[i] || !sl.block[i]) {
                s.selectNone();
                return;
            }
        }
        sl.op = OP_SET;
        s.sel = SEL_HYPER;
        s.slabs.assign(1, sl);
        s.pts.clear();
        return;
    }
    if (op < H5S_SELECT_OR || op > H5S_SELECT_NOTA) {
        fail("invalid selection operation");
    }
    if (s.sel == SEL_POINTS) {
        fail("cannot combine a hyperslab with a point selection");
    }
    if (s.sel == SEL_ALL) {
        if (op == H5S_SELECT_OR) {
            return;
        }
        Slab a;
        a.op = OP_SET;
        a.start.assign(r, 0);
        a.stride.assign(r, 1);
        a.count.assign(r, 1);
        a.block = s.dims;
        s.slabs.assign(1, a);
        s.sel = SEL_HYPER;
    }
    if (s.sel == SEL_NONE) {
        if (op == H5S_SELECT_OR || op == H5S_SELECT_XOR || op == H5S_SELECT_NOTA) {
            sl.op = OP_SET;
            s.slabs.assign(1, sl);
            s.sel = SEL_HYPER;
        }
        return;
    }
    s.slabs.push_back(sl);
    if (op != H5S_SELECT_OR && !s.nselected()) {
        s.selectNone();
    }
}
herr_t H5Sselect_hyperslab(hid_t sid, H5S_seloper_t op, const hsize_t start[], const hsize_t stride[], const hsize_t count[], const hsize_t block[]) {
    H5_TRY
    selectSlab(space(sid), op, start, stride, count, block);
    return 0;
    H5_END(-1)
}
hid_t H5Scombine_hyperslab(hid_t sid, H5S_seloper_t op, const hsize_t start[], const hsize_t stride[], const hsize_t count[], const hsize_t block[]) {
    H5_TRY
    Shape s = space(sid);
    selectSlab(s, op, start, stride, count, block);
    return newSpace(s);
    H5_END(-1)
}
herr_t H5Sselect_elements(hid_t sid, H5S_seloper_t op, size_t n, const hsize_t* coord) {
    H5_TRY
    Shape& s = space(sid);
    int r = std::max(1, s.rank());
    std::vector<u64> c(coord, coord + n * r);
    for (size_t i = 0; i < n * (size_t)s.rank(); i++)
        if (c[i] >= s.dims[i % s.rank()]) {
            fail("point is outside the dataspace");
        }
    if (op == H5S_SELECT_SET || s.sel != SEL_POINTS) {
        if (op != H5S_SELECT_SET && s.sel == SEL_HYPER) {
            fail("cannot combine points with a hyperslab");
        }
        s.pts = c;
    } else if (op == H5S_SELECT_APPEND) {
        s.pts.insert(s.pts.end(), c.begin(), c.end());
    } else if (op == H5S_SELECT_PREPEND) {
        s.pts.insert(s.pts.begin(), c.begin(), c.end());
    } else {
        fail("invalid operation for point selections");
    }
    s.sel = SEL_POINTS;
    s.slabs.clear();
    return 0;
    H5_END(-1)
}
hssize_t H5Sget_select_npoints(hid_t sid) {
    H5_TRY
    return (hssize_t)space(sid).nselected();
    H5_END(-1)
}
H5S_sel_type H5Sget_select_type(hid_t sid) {
    H5_TRY
    switch (space(sid).sel) {
        case SEL_NONE:
            return H5S_SEL_NONE;
        case SEL_ALL:
            return H5S_SEL_ALL;
        case SEL_POINTS:
            return H5S_SEL_POINTS;
        default:
            return H5S_SEL_HYPERSLABS;
    }
    H5_END(H5S_SEL_ERROR)
}
herr_t H5Sget_select_bounds(hid_t sid, hsize_t start[], hsize_t end[]) {
    H5_TRY
    Shape& s = space(sid);
    std::vector<u64> lo, hi;
    if (!s.bounds(lo, hi)) {
        fail("selection is empty");
    }
    for (int i = 0; i < s.rank(); i++) {
        start[i] = lo[i];
        end[i] = hi[i];
    }
    return 0;
    H5_END(-1)
}
hssize_t H5Sget_select_hyper_nblocks(hid_t sid) {
    H5_TRY
    Shape& s = space(sid);
    if (s.sel != SEL_HYPER) {
        fail("not a hyperslab selection");
    }
    return (hssize_t)(hyperBlocks(s).size() / (2 * s.rank()));
    H5_END(-1)
}
herr_t H5Sget_select_hyper_blocklist(hid_t sid, hsize_t sb, hsize_t nb, hsize_t buf[]) {
    H5_TRY
    Shape& s = space(sid);
    if (s.sel != SEL_HYPER) {
        fail("not a hyperslab selection");
    }
    std::vector<u64> b = hyperBlocks(s);
    size_t w = 2 * s.rank();
    for (hsize_t i = 0; i < nb && (sb + i) * w < b.size(); i++)
        for (size_t k = 0; k < w; k++) {
            buf[i * w + k] = b[(size_t)((sb + i) * w + k)];
        }
    return 0;
    H5_END(-1)
}
hssize_t H5Sget_select_elem_npoints(hid_t sid) {
    H5_TRY
    Shape& s = space(sid);
    if (s.sel != SEL_POINTS) {
        fail("not a point selection");
    }
    return (hssize_t)s.nselected();
    H5_END(-1)
}
herr_t H5Sget_select_elem_pointlist(hid_t sid, hsize_t sp, hsize_t np, hsize_t buf[]) {
    H5_TRY
    Shape& s = space(sid);
    size_t r = s.rank();
    for (hsize_t i = 0; i < np && (sp + i) * r < s.pts.size(); i++)
        for (size_t k = 0; k < r; k++) {
            buf[i * r + k] = s.pts[(size_t)((sp + i) * r + k)];
        }
    return 0;
    H5_END(-1)
}
htri_t H5Sis_regular_hyperslab(hid_t sid) {
    H5_TRY
    Shape& s = space(sid);
    return s.sel == SEL_HYPER && simplified(s).slabs.size() == 1;
    H5_END(-1)
}
htri_t H5Sget_regular_hyperslab(hid_t sid, hsize_t st[], hsize_t sd[], hsize_t ct[], hsize_t bk[]) {
    H5_TRY
    const Shape s = simplified(space(sid));
    if (!(s.sel == SEL_HYPER && s.slabs.size() == 1)) {
        fail("not a regular hyperslab");
    }
    const Slab& sl = s.slabs[0];
    for (int i = 0; i < s.rank(); i++) {
        if (st) {
            st[i] = sl.start[i];
        }
        if (sd) {
            sd[i] = sl.stride[i];
        }
        if (ct) {
            ct[i] = sl.count[i];
        }
        if (bk) {
            bk[i] = sl.block[i];
        }
    }
    return 1;
    H5_END(-1)
}
htri_t H5Sselect_shape_same(hid_t a, hid_t b) {
    H5_TRY
    return sameShape(space(a), space(b));
    H5_END(-1)
}

/* ================================================================ H5T */
hid_t H5Tcreate(H5T_class_t cls, size_t size) {
    H5_TRY
    TypeP t(new Type());
    t->cls = (TClass)cls;
    t->size = size;
    switch (cls) {
        case H5T_COMPOUND:
        case H5T_OPAQUE:
            break;
        case H5T_ENUM:
            t->base = mkint((int)size, true);
            break;
        case H5T_STRING:
            t = mkstr(size == H5T_VARIABLE ? 0 : size, size == H5T_VARIABLE, 0, 0);
            break;
        default:
            fail("H5Tcreate supports compound, opaque, enum and string classes");
    }
    return newType(t);
    H5_END(-1)
}
hid_t H5Tcopy(hid_t id) {
    H5_TRY
    int k = kindOf(id);
    if (k == NH5_DATASET) {
        return newType(clone(mtypeOfFile(ent(id)->ds->ftype)));
    }
    if (k == NH5_ATTR) {
        Ent* e = ent(id);
        Attr a;
        if (!findAttr(*e->attr->node, e->attr->name, a)) {
            fail("attribute vanished");
        }
        return newType(clone(mtypeOfFile(a.type)));
    }
    return newType(clone(typeOf(id)));
    H5_END(-1)
}
herr_t H5Tclose(hid_t id) {
    H5_TRY
    if (typeOf(id)->locked && (id >> 40) == NH5_TYPE && (id & 0xffffffffffLL) < 0x10000) {
        fail("cannot close a predefined datatype");
    }
    release(id);
    return 0;
    H5_END(-1)
}
htri_t H5Tequal(hid_t a, hid_t b) {
    H5_TRY
    return same(*typeOf(a), *typeOf(b)) ? 1 : 0;
    H5_END(-1)
}
herr_t H5Tlock(hid_t id) {
    H5_TRY
    typeOf(id)->locked = true;
    return 0;
    H5_END(-1)
}
H5T_class_t H5Tget_class(hid_t id) {
    H5_TRY
    return (H5T_class_t)typeOf(id)->cls;
    H5_END(H5T_NO_CLASS)
}
static bool hasClass(const Type& t, int c) {
    if (t.cls == c) {
        return true;
    }
    if (t.cls == T_COMPOUND) {
        for (size_t i = 0; i < t.fields.size(); i++)
            if (hasClass(*t.fields[i].type, c)) {
                return true;
            }
    }
    if ((t.cls == T_ARRAY || t.cls == T_VLEN) && t.base) {
        return hasClass(*t.base, c);
    }
    return false;
}
htri_t H5Tdetect_class(hid_t id, H5T_class_t c) {
    H5_TRY
    TypeP t = typeOf(id);
    if (c == H5T_STRING && t->cls == T_STRING) {
        return 1;
    }
    if (c == H5T_VLEN && t->cls == T_STRING && t->vstr) {
        return 0;
    }
    return hasClass(*t, c);
    H5_END(-1)
}
size_t H5Tget_size(hid_t id) {
    H5_TRY
    return typeOf(id)->size;
    H5_END(0)
}
/* the bits that a number uses, and its size: no smaller than they need */
static void placeBits(Type& t, u64 prec, u64 off, size_t size) {
    if (!prec || size > 16 || prec > 128 || off > 128) {
        fail("a number cannot have %llu bits in %zu bytes", (unsigned long long)prec, size);
    }
    if (t.cls == T_FLOAT && (t.signpos >= prec || t.epos + (u64)t.esize > prec || t.mpos + (u64)t.msize > prec)) {
        fail("the fields of a floating-point number do not fit %llu bits: change them first", (unsigned long long)prec);
    }
    t.prec = (u16)prec;
    t.bitoff = (u16)off;
    t.size = std::max<size_t>(size, (size_t)(prec + off + 7) / 8);
}

static TypeP numberType(hid_t id, bool change) {
    TypeP t = change ? mutableType(id) : typeOf(id);
    if (t->cls != T_INT && t->cls != T_BITS && t->cls != T_FLOAT) {
        fail("not a number or bit field datatype");
    }
    return t;
}

static TypeP floatType(hid_t id, bool change) {
    TypeP t = numberType(id, change);
    if (t->cls != T_FLOAT) {
        fail("not a floating-point datatype");
    }
    return t;
}

herr_t H5Tset_size(hid_t id, size_t size) {
    H5_TRY
    TypeP t = mutableType(id);
    if (t->cls == T_STRING) {
        t->vstr = size == H5T_VARIABLE;
        t->size = t->vstr ? sizeof(char*) : size;
        if (!size) {
            fail("string size must be positive");
        }
    } else if (t->cls == T_COMPOUND) {
        for (size_t i = 0; i < t->fields.size(); i++)
            if (t->fields[i].off + t->fields[i].type->size > size) {
                fail("size is too small for the compound members");
            }
        t->size = size;
    } else if (t->cls == T_INT || t->cls == T_BITS || t->cls == T_OPAQUE) {
        if (size == H5T_VARIABLE) {
            fail("only strings can be variable length");
        }
        if (!size) {
            fail("the size must be positive");
        }
        if (t->cls == T_OPAQUE) {
            t->size = size;
        } else {
            const u64 bits = 8 * (u64)size;     // fewer bytes: as many of the bits as they hold
            placeBits(*t, std::min<u64>(t->prec, bits), t->bitoff + (u64)t->prec > bits ? bits - std::min<u64>(t->prec, bits) : t->bitoff, size);
        }
    } else if (t->cls == T_FLOAT) {
        if (size == H5T_VARIABLE || !size) {
            fail("not a size for a number");
        }
        placeBits(*t, std::min<u64>(t->prec, 8 * (u64)size), 0, size);
    } else {
        fail("cannot change the size of this datatype");
    }
    return 0;
    H5_END(-1)
}
static H5T_order_t orderOf(const Type& t) {
    if (t.base) {
        return orderOf(*t.base);
    }
    if (t.cls == T_COMPOUND) {
        H5T_order_t all = H5T_ORDER_NONE;
        for (const Field& f : t.fields) {
            const H5T_order_t o = orderOf(*f.type);
            if (o != H5T_ORDER_NONE && o != all) {
                all = all == H5T_ORDER_NONE ? o : H5T_ORDER_MIXED;
            }
        }
        return all;
    }
    if (t.cls == T_OPAQUE || t.cls == T_REF || (t.cls == T_STRING && !t.vstr)) {
        return H5T_ORDER_NONE;
    }
    return t.be ? H5T_ORDER_BE : H5T_ORDER_LE;
}

H5T_order_t H5Tget_order(hid_t id) {
    H5_TRY
    return orderOf(*typeOf(id));
    H5_END(H5T_ORDER_ERROR)
}
herr_t H5Tset_order(hid_t id, H5T_order_t o) {
    H5_TRY
    TypeP t = mutableType(id);
    if (o != H5T_ORDER_LE && o != H5T_ORDER_BE && o != H5T_ORDER_NONE) {
        fail("unsupported byte order");
    }
    if (o == H5T_ORDER_NONE) {
        return 0;
    }
    if (t->cls == T_ENUM) {
        if (!t->evals.empty()) {
            fail("the byte order has to be set before the members are added");
        }
        t->base = clone(t->base);
        t->base->be = o == H5T_ORDER_BE;
        return 0;
    }
    t->be = o == H5T_ORDER_BE;
    return 0;
    H5_END(-1)
}
size_t H5Tget_precision(hid_t id) {
    H5_TRY
    TypeP t = typeOf(id);
    return t->prec ? t->prec : 8 * t->size;
    H5_END(0)
}
herr_t H5Tset_precision(hid_t id, size_t p) {
    H5_TRY
    TypeP t = numberType(id, true);
    const u64 bits = 8 * (u64)t->size;
    placeBits(*t, p, p + t->bitoff <= bits ? t->bitoff : (p <= bits ? bits - p : 0), t->size);
    return 0;
    H5_END(-1)
}
int H5Tget_offset(hid_t id) {
    H5_TRY
    return numberType(id, false)->bitoff;
    H5_END(-1)
}
herr_t H5Tset_offset(hid_t id, size_t o) {
    H5_TRY
    TypeP t = numberType(id, true);
    placeBits(*t, t->prec, o, t->size);
    return 0;
    H5_END(-1)
}
herr_t H5Tget_pad(hid_t id, H5T_pad_t* lsb, H5T_pad_t* msb) {
    H5_TRY
    const u8 pad = numberType(id, false)->pad;
    if (lsb) {
        *lsb = pad & 1 ? H5T_PAD_ONE : H5T_PAD_ZERO;
    }
    if (msb) {
        *msb = pad & 2 ? H5T_PAD_ONE : H5T_PAD_ZERO;
    }
    return 0;
    H5_END(-1)
}
static u8 padBit(H5T_pad_t p) {
    if (p != H5T_PAD_ZERO && p != H5T_PAD_ONE) {
        fail("unused bits can only be zeros or ones");
    }
    return p == H5T_PAD_ONE;
}

herr_t H5Tset_pad(hid_t id, H5T_pad_t lsb, H5T_pad_t msb) {
    H5_TRY
    TypeP t = numberType(id, true);
    t->pad = (u8)((t->pad & 4) | padBit(lsb) | padBit(msb) << 1);
    return 0;
    H5_END(-1)
}
H5T_sign_t H5Tget_sign(hid_t id) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls == T_ENUM) {
        t = t->base;
    }
    if (t->cls != T_INT) {
        fail("not an integer datatype");
    }
    return t->sign ? H5T_SGN_2 : H5T_SGN_NONE;
    H5_END(H5T_SGN_ERROR)
}
herr_t H5Tset_sign(hid_t id, H5T_sign_t s) {
    H5_TRY
    TypeP t = mutableType(id);
    if (t->cls != T_INT) {
        fail("not an integer datatype");
    }
    t->sign = s == H5T_SGN_2;
    return 0;
    H5_END(-1)
}
herr_t H5Tget_fields(hid_t id, size_t* spos, size_t* epos, size_t* esize, size_t* mpos, size_t* msize) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls != T_FLOAT) {
        fail("not a floating-point datatype");
    }
    if (spos) {
        *spos = t->signpos;
    }
    if (epos) {
        *epos = t->epos;
    }
    if (esize) {
        *esize = t->esize;
    }
    if (mpos) {
        *mpos = t->mpos;
    }
    if (msize) {
        *msize = t->msize;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Tset_fields(hid_t id, size_t spos, size_t epos, size_t esize, size_t mpos, size_t msize) {
    H5_TRY
    TypeP t = floatType(id, true);
    if (spos >= t->prec || epos + esize > t->prec || mpos + msize > t->prec || !esize || !msize || (epos < mpos + msize && mpos < epos + esize)
            || (spos >= epos && spos < epos + esize) || (spos >= mpos && spos < mpos + msize)) {
        fail("these fields overlap or do not fit the number");
    }
    t->signpos = (u8)spos;
    t->epos = (u8)epos;
    t->esize = (u8)esize;
    t->mpos = (u8)mpos;
    t->msize = (u8)msize;
    return 0;
    H5_END(-1)
}
size_t H5Tget_ebias(hid_t id) {
    H5_TRY
    return floatType(id, false)->ebias;
    H5_END(0)
}
herr_t H5Tset_ebias(hid_t id, size_t b) {
    H5_TRY
    floatType(id, true)->ebias = (u32)b;
    return 0;
    H5_END(-1)
}
H5T_norm_t H5Tget_norm(hid_t id) {
    H5_TRY
    int n = floatType(id, false)->norm;
    return n == 2 ? H5T_NORM_IMPLIED : (n == 1 ? H5T_NORM_MSBSET : H5T_NORM_NONE);
    H5_END(H5T_NORM_ERROR)
}
herr_t H5Tset_norm(hid_t id, H5T_norm_t n) {
    H5_TRY
    floatType(id, true)->norm = n == H5T_NORM_IMPLIED ? 2 : (n == H5T_NORM_MSBSET ? 1 : 0);
    return 0;
    H5_END(-1)
}
H5T_pad_t H5Tget_inpad(hid_t id) {
    H5_TRY
    return floatType(id, false)->pad & 4 ? H5T_PAD_ONE : H5T_PAD_ZERO;
    H5_END(H5T_PAD_ERROR)
}
herr_t H5Tset_inpad(hid_t id, H5T_pad_t p) {
    H5_TRY
    TypeP t = floatType(id, true);
    t->pad = (u8)((t->pad & 3) | padBit(p) << 2);
    return 0;
    H5_END(-1)
}
H5T_cset_t H5Tget_cset(hid_t id) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls != T_STRING) {
        fail("not a string datatype");
    }
    return (H5T_cset_t)t->cset;
    H5_END(H5T_CSET_ERROR)
}
herr_t H5Tset_cset(hid_t id, H5T_cset_t c) {
    H5_TRY
    TypeP t = mutableType(id);
    if (t->cls != T_STRING) {
        fail("not a string datatype");
    }
    t->cset = (u8)c;
    return 0;
    H5_END(-1)
}
H5T_str_t H5Tget_strpad(hid_t id) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls != T_STRING) {
        fail("not a string datatype");
    }
    return (H5T_str_t)t->strpad;
    H5_END(H5T_STR_ERROR)
}
herr_t H5Tset_strpad(hid_t id, H5T_str_t p) {
    H5_TRY
    TypeP t = mutableType(id);
    if (t->cls != T_STRING) {
        fail("not a string datatype");
    }
    t->strpad = (u8)p;
    return 0;
    H5_END(-1)
}
htri_t H5Tis_variable_str(hid_t id) {
    H5_TRY
    TypeP t = typeOf(id);
    return t->cls == T_STRING && t->vstr;
    H5_END(-1)
}
int H5Tget_nmembers(hid_t id) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls != T_COMPOUND && t->cls != T_ENUM) {
        fail("not a compound or enum datatype");
    }
    return (int)t->fields.size();
    H5_END(-1)
}
static const Field& member(const TypeP& t, unsigned i) {
    if ((t->cls != T_COMPOUND && t->cls != T_ENUM) || i >= t->fields.size()) {
        fail("member index out of range");
    }
    return t->fields[i];
}
H5T_class_t H5Tget_member_class(hid_t id, unsigned i) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls != T_COMPOUND) {
        fail("not a compound datatype");
    }
    return (H5T_class_t)member(t, i).type->cls;
    H5_END(H5T_NO_CLASS)
}
char* H5Tget_member_name(hid_t id, unsigned i) {
    H5_TRY
    const std::string& n = member(typeOf(id), i).name;
    char* s = (char*)malloc(n.size() + 1);
    memcpy(s, n.c_str(), n.size() + 1);
    return s;
    H5_END(nullptr)
}
int H5Tget_member_index(hid_t id, const char* name) {
    H5_TRY
    TypeP t = typeOf(id);
    for (size_t i = 0; i < t->fields.size(); i++)
        if (t->fields[i].name == name) {
            return (int)i;
        }
    fail("member '%s' not found", name);
    H5_END(-1)
}
size_t H5Tget_member_offset(hid_t id, unsigned i) {
    H5_TRY
    return member(typeOf(id), i).off;
    H5_END(0)
}
hid_t H5Tget_member_type(hid_t id, unsigned i) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls != T_COMPOUND) {
        fail("not a compound datatype");
    }
    return newType(clone(member(t, i).type));
    H5_END(-1)
}
herr_t H5Tget_member_value(hid_t id, unsigned i, void* v) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls != T_ENUM || i >= t->evals.size()) {
        fail("not an enum member");
    }
    memcpy(v, t->evals[i].data(), t->evals[i].size());
    return 0;
    H5_END(-1)
}
herr_t H5Tinsert(hid_t pid, const char* name, size_t off, hid_t mid) {
    H5_TRY
    TypeP t = mutableType(pid), m = typeOf(mid);
    if (t->cls != T_COMPOUND) {
        fail("not a compound datatype");
    }
    for (size_t i = 0; i < t->fields.size(); i++)
        if (t->fields[i].name == name) {
            fail("member '%s' already exists", name);
        }
    if (off + m->size > t->size) {
        fail("member extends past the end of the compound type");
    }
    Field f;
    f.name = name;
    f.off = off;
    f.type = clone(m);
    f.type->named = UNDEF;
    t->fields.push_back(f);
    return 0;
    H5_END(-1)
}
herr_t H5Tpack(hid_t id) {
    H5_TRY
    TypeP t = mutableType(id);
    if (t->cls != T_COMPOUND) {
        fail("not a compound datatype");
    }
    std::vector<size_t> ord(t->fields.size());
    for (size_t i = 0; i < ord.size(); i++) {
        ord[i] = i;
    }
    std::sort(ord.begin(), ord.end(), [&](size_t a, size_t b) {
        return t->fields[a].off < t->fields[b].off;
    });
    size_t o = 0;
    for (size_t k = 0; k < ord.size(); k++) {
        t->fields[ord[k]].off = o;
        o += t->fields[ord[k]].type->size;
    }
    t->size = o ? o : 1;
    return 0;
    H5_END(-1)
}
hid_t H5Tenum_create(hid_t base) {
    H5_TRY
    TypeP b = typeOf(base);
    if (b->cls != T_INT) {
        fail("enum base type must be an integer");
    }
    TypeP t(new Type());
    t->cls = T_ENUM;
    t->base = clone(b);
    t->size = b->size;
    return newType(t);
    H5_END(-1)
}
herr_t H5Tenum_insert(hid_t id, const char* name, const void* v) {
    H5_TRY
    TypeP t = mutableType(id);
    if (t->cls != T_ENUM) {
        fail("not an enum datatype");
    }
    Bytes b((const u8*)v, (const u8*)v + t->size);
    for (size_t i = 0; i < t->fields.size(); i++)
        if (t->fields[i].name == name || t->evals[i] == b) {
            fail("enum name or value already exists");
        }
    Field f;
    f.name = name;
    f.off = 0;
    f.type = t->base;
    t->fields.push_back(f);
    t->evals.push_back(b);
    return 0;
    H5_END(-1)
}
herr_t H5Tenum_nameof(hid_t id, const void* v, char* name, size_t size) {
    H5_TRY
    TypeP t = typeOf(id);
    for (size_t i = 0; i < t->evals.size(); i++)
        if (!memcmp(t->evals[i].data(), v, t->size)) {
            putName(t->fields[i].name, name, size);
            return 0;
        }
    if (name && size) {
        name[0] = 0;
    }
    fail("value is not a member of the enum");
    H5_END(-1)
}
herr_t H5Tenum_valueof(hid_t id, const char* name, void* v) {
    H5_TRY
    TypeP t = typeOf(id);
    for (size_t i = 0; i < t->fields.size(); i++)
        if (t->fields[i].name == name) {
            memcpy(v, t->evals[i].data(), t->size);
            return 0;
        }
    fail("enum member '%s' not found", name);
    H5_END(-1)
}
hid_t H5Tarray_create2(hid_t base, unsigned nd, const hsize_t dim[]) {
    H5_TRY
    TypeP b = typeOf(base);
    TypeP t(new Type());
    t->cls = T_ARRAY;
    t->base = clone(b);
    u64 n = 1;
    for (unsigned i = 0; i < nd; i++) {
        t->adims.push_back(dim[i]);
        n *= dim[i];
    }
    t->size = (size_t)(n * b->size);
    return newType(t);
    H5_END(-1)
}
hid_t H5Tarray_create1(hid_t base, int nd, const hsize_t dim[], const int*) {
    return H5Tarray_create2(base, (unsigned)nd, dim);
}
int H5Tget_array_ndims(hid_t id) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls != T_ARRAY) {
        fail("not an array datatype");
    }
    return (int)t->adims.size();
    H5_END(-1)
}
int H5Tget_array_dims2(hid_t id, hsize_t dims[]) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls != T_ARRAY) {
        fail("not an array datatype");
    }
    for (size_t i = 0; i < t->adims.size(); i++) {
        dims[i] = t->adims[i];
    }
    return (int)t->adims.size();
    H5_END(-1)
}
int H5Tget_array_dims1(hid_t id, hsize_t dims[], int perm[]) {
    int n = H5Tget_array_dims2(id, dims);
    if (perm)
        for (int i = 0; i < n; i++) {
            perm[i] = i;
        }
    return n;
}
hid_t H5Tcomplex_create(hid_t base) {
    H5_TRY
    return newType(mkcomplex(typeOf(base)));
    H5_END(-1)
}
hid_t H5Tvlen_create(hid_t base) {
    H5_TRY
    TypeP t(new Type());
    t->cls = T_VLEN;
    t->base = clone(typeOf(base));
    t->size = sizeof(hvl_t);
    return newType(t);
    H5_END(-1)
}
hid_t H5Tget_super(hid_t id) {
    H5_TRY
    TypeP t = typeOf(id);
    if (!t->base) {
        fail("datatype has no parent type");
    }
    return newType(clone(t->base));
    H5_END(-1)
}
hid_t H5Tget_native_type(hid_t id, H5T_direction_t) {
    H5_TRY
    return newType(nativeOf(typeOf(id)));
    H5_END(-1)
}
static herr_t commitType(hid_t loc, const char* name, hid_t tid, bool parents, int order = 0) {
    File* f;
    Ent* e;
    std::string leaf;
    NodeP parent;
    if (name) {
        parent = parentOf(loc, name, leaf, f, e, parents);
    } else {
        NodeP n;
        e = &locOf(loc, f, n);
    }
    TypeP t = typeOf(tid);
    if (f->jw) {
        fail("a JData file cannot hold named types");
    }
    if (t->named != UNDEF) {
        fail("datatype is already committed");
    }
    if (t->locked) {
        fail("cannot commit a predefined datatype (copy it first)");
    }
    Wr w;
    encodeType(w, *fileLayout(t));
    NodeP n = f->newNode(w.size() + 64);
    n->add(M_DTYPE, w.b, 1);
    Wr ai;
    n->add(M_AINFO, encodeAinfo());
    orderAttrs(*n, order);
    if (name) {
        Link l;
        l.name = leaf;
        l.addr = n->addr;
        addLink(*parent, l);
    }
    t->named = n->addr;
    t->nfile = f;
    t->locked = true;
    ent(tid)->file = f->shared_from_this();
    ent(tid)->node = n;
    ent(tid)->path = name ? joinPath(e->path, name) : "";
    return 0;
}
herr_t H5Tcommit2(hid_t loc, const char* name, hid_t tid, hid_t lcpl, hid_t tcpl, hid_t) {
    H5_TRY
    return commitType(loc, name, tid, plOf(lcpl).mkparents, plOf(tcpl).dc.attrorder);
    H5_END(-1)
}
herr_t H5Tcommit1(hid_t loc, const char* name, hid_t tid) {
    H5_TRY
    return commitType(loc, name, tid, false);
    H5_END(-1)
}
herr_t H5Tcommit_anon(hid_t loc, hid_t tid, hid_t tcpl, hid_t) {
    H5_TRY
    return commitType(loc, nullptr, tid, false, plOf(tcpl).dc.attrorder);
    H5_END(-1)
}
htri_t H5Tcommitted(hid_t id) {
    H5_TRY
    return typeOf(id)->named != UNDEF;
    H5_END(-1)
}
hid_t H5Topen2(hid_t loc, const char* name, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = nodeAt(loc, name, f, e);
    if (n->kind() != N_TYPE) {
        fail("'%s' is not a named datatype", name);
    }
    return openNode(e->file, n, joinPath(e->path, name));
    H5_END(-1)
}
hid_t H5Topen1(hid_t loc, const char* name) {
    return H5Topen2(loc, name, H5P_DEFAULT);
}
hid_t H5Tget_create_plist(hid_t id) {
    H5_TRY
    typeOf(id);
    return newPL(11);
    H5_END(-1)
}
herr_t H5Tflush(hid_t id) {
    H5_TRY
    typeOf(id);
    return 0;
    H5_END(-1)
}
herr_t H5Trefresh(hid_t id) {
    H5_TRY
    typeOf(id);
    return 0;
    H5_END(-1)
}
herr_t H5Tset_tag(hid_t id, const char* tag) {
    H5_TRY
    TypeP t = mutableType(id);
    if (t->cls != T_OPAQUE) {
        fail("not an opaque datatype");
    }
    t->tag = tag;
    return 0;
    H5_END(-1)
}
char* H5Tget_tag(hid_t id) {
    H5_TRY
    TypeP t = typeOf(id);
    if (t->cls != T_OPAQUE) {
        fail("not an opaque datatype");
    }
    char* s = (char*)malloc(t->tag.size() + 1);
    memcpy(s, t->tag.c_str(), t->tag.size() + 1);
    return s;
    H5_END(nullptr)
}
herr_t H5Tconvert(hid_t src, hid_t dst, size_t n, void* buf, void* bkg, hid_t) {
    H5_TRY
    TypeP s = typeOf(src), d = typeOf(dst);
    Bytes in((u8*)buf, (u8*)buf + n * s->size), out(n * d->size);
    if (bkg && d->cls == T_COMPOUND) {          // the members that the source does not have
        memcpy(out.data(), bkg, out.size());
    }
    Conv c;
    c.run(*s, in.data(), *d, out.data(), n);
    memcpy(buf, out.data(), out.size());
    return 0;
    H5_END(-1)
}
herr_t H5Tencode(hid_t id, void* buf, size_t* nalloc) {
    H5_TRY
    Wr w;
    encodeType(w, *fileLayout(typeOf(id)));
    size_t need = w.size() + 2;
    if (buf && *nalloc >= need) {
        ((u8*)buf)[0] = 0;     // type marker (H5O_DTYPE_ID would be 3)
        ((u8*)buf)[1] = 1;     // version
        memcpy((u8*)buf + 2, w.b.data(), w.size());
    }
    *nalloc = need;
    return 0;
    H5_END(-1)
}
hid_t H5Tdecode(const void* buf) {
    H5_TRY
    const u8* p = (const u8*)buf;
    Rd r(p + 2, 1 << 20);
    return newType(mtypeOfFile(decodeType(r, nullptr)));
    H5_END(-1)
}

/* ================================================================ H5A */
static Ent* attrEnt(hid_t id) {
    return ent(id, NH5_ATTR);
}
static Attr attrOf(Ent* e) {
    Attr a;
    if (!findAttr(*e->attr->node, e->attr->name, a)) {
        fail("attribute '%s' no longer exists", e->attr->name.c_str());
    }
    return a;
}
static hid_t newAttrId(const Ent& owner, const NodeP& n, const std::string& name, const char* oname) {
    Ent ae;
    ae.file = n->f->shared_from_this();
    ae.attr.reset(new AttrRef());
    ae.attr->node = n;
    ae.attr->name = name;
    ae.path = oname && *oname && strcmp(oname, ".") ? joinPath(owner.path, oname) : owner.path;
    return newId(NH5_ATTR, ae);
}
static hid_t createAttr(hid_t loc, const char* oname, const char* name, hid_t tid, hid_t sid) {
    File* f;
    Ent* e;
    NodeP n = nodeAt(loc, oname, f, e);
    if (!f->rw) {
        fail("no write intent on file");
    }
    Attr dummy;
    if (findAttr(*n, name, dummy)) {
        fail("attribute '%s' already exists", name);
    }
    TypeP mt = typeOf(tid);
    Attr a;
    a.name = name;
    a.type = fileLayout(mt);
    if (a.type == mt) {
        a.type = clone(mt);
    }
    if (mt->named != UNDEF && mt->nfile == f) {
        a.type->named = mt->named;
        a.type->nfile = f;
    }
    a.shape = extentOf(space(sid));
    a.data.assign((size_t)(a.shape.npoints() * a.type->size), 0);
    a.cset = 0;
    putAttr(*n, a);
    return newAttrId(*e, n, name, oname);
}
hid_t H5Acreate2(hid_t loc, const char* name, hid_t tid, hid_t sid, hid_t, hid_t) {
    H5_TRY
    return createAttr(loc, nullptr, name, tid, sid);
    H5_END(-1)
}
hid_t H5Acreate1(hid_t loc, const char* name, hid_t tid, hid_t sid, hid_t) {
    H5_TRY
    return createAttr(loc, nullptr, name, tid, sid);
    H5_END(-1)
}
hid_t H5Acreate_by_name(hid_t loc, const char* oname, const char* name, hid_t tid, hid_t sid, hid_t, hid_t, hid_t) {
    H5_TRY
    return createAttr(loc, oname, name, tid, sid);
    H5_END(-1)
}
hid_t H5Aopen_by_name(hid_t loc, const char* oname, const char* name, hid_t, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = nodeAt(loc, oname, f, e);
    Attr a;
    if (!findAttr(*n, name, a)) {
        fail("can't open attribute '%s'", name);
    }
    return newAttrId(*e, n, name, oname);
    H5_END(-1)
}
hid_t H5Aopen(hid_t obj, const char* name, hid_t aapl) {
    return H5Aopen_by_name(obj, ".", name, aapl, H5P_DEFAULT);
}
hid_t H5Aopen_name(hid_t loc, const char* name) {
    return H5Aopen_by_name(loc, ".", name, H5P_DEFAULT, H5P_DEFAULT);
}
hid_t H5Aopen_by_idx(hid_t loc, const char* oname, H5_index_t it, H5_iter_order_t ord, hsize_t n, hid_t, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP o = nodeAt(loc, oname, f, e);
    std::vector<Attr> v = attrsOrdered(*o, it, ord);
    if (n >= v.size()) {
        fail("attribute index out of range");
    }
    return newAttrId(*e, o, v[(size_t)n].name, oname);
    H5_END(-1)
}
hid_t H5Aopen_idx(hid_t loc, unsigned idx) {
    return H5Aopen_by_idx(loc, ".", H5_INDEX_CRT_ORDER, H5_ITER_NATIVE, idx, H5P_DEFAULT, H5P_DEFAULT);
}
herr_t H5Aclose(hid_t id) {
    H5_TRY
    attrEnt(id);
    release(id);
    return 0;
    H5_END(-1)
}
herr_t H5Aread(hid_t id, hid_t tid, void* buf) {
    H5_TRY
    Ent* e = attrEnt(id);
    Attr a = attrOf(e);
    TypeP mt = typeOf(tid);
    if (!a.type->hasvlen() && !same(*a.type, *mt) && !convertible(*a.type, *mt)) {
        fail("cannot convert attribute type %s to %s", a.type->desc().c_str(), mt->desc().c_str());
    }
    Conv c;
    c.f = e->file.get();
    c.srcfile = true;
    c.run(*a.type, a.data.data(), *mt, (u8*)buf, (size_t)a.shape.npoints());
    return 0;
    H5_END(-1)
}
herr_t H5Awrite(hid_t id, hid_t tid, const void* buf) {
    H5_TRY
    Ent* e = attrEnt(id);
    if (!e->file->rw) {
        fail("no write intent on file");
    }
    Attr a = attrOf(e);
    TypeP mt = typeOf(tid);
    Conv c;
    c.f = e->file.get();
    c.dstfile = true;
    a.data.assign(a.data.size(), 0);
    c.run(*mt, (const u8*)buf, *a.type, a.data.data(), (size_t)a.shape.npoints());
    if (mt->cls == T_STRING) {
        a.cset = mt->cset;
    }
    putAttr(*e->attr->node, a);
    return 0;
    H5_END(-1)
}
ssize_t H5Aget_name(hid_t id, size_t size, char* buf) {
    H5_TRY
    return putName(attrEnt(id)->attr->name, buf, size);
    H5_END(-1)
}
ssize_t H5Aget_name_by_idx(hid_t loc, const char* oname, H5_index_t it, H5_iter_order_t ord, hsize_t n, char* name, size_t size, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP o = nodeAt(loc, oname, f, e);
    std::vector<Attr> v = attrsOrdered(*o, it, ord);
    if (n >= v.size()) {
        fail("attribute index out of range");
    }
    return putName(v[(size_t)n].name, name, size);
    H5_END(-1)
}
hid_t H5Aget_space(hid_t id) {
    H5_TRY
    return newSpace(attrOf(attrEnt(id)).shape);
    H5_END(-1)
}
hid_t H5Aget_type(hid_t id) {
    H5_TRY
    Attr a = attrOf(attrEnt(id));
    TypeP t = mtypeOfFile(a.type);
    t->named = a.type->named;
    t->nfile = a.type->nfile;
    return storedTypeId(t);
    H5_END(-1)
}
hid_t H5Aget_create_plist(hid_t id) {
    H5_TRY
    PList p;
    p.cset = attrOf(attrEnt(id)).cset;
    return newPL(14, &p);
    H5_END(-1)
}
static void ainfo(const Attr& a, H5A_info_t* ai) {
    memset(ai, 0, sizeof(*ai));
    ai->corder_valid = a.corder >= 0;
    ai->corder = (H5O_msg_crt_idx_t)(a.corder < 0 ? 0 : a.corder);
    ai->cset = (H5T_cset_t)a.cset;
    ai->data_size = a.data.size();
}
herr_t H5Aget_info(hid_t id, H5A_info_t* ai) {
    H5_TRY
    ainfo(attrOf(attrEnt(id)), ai);
    return 0;
    H5_END(-1)
}
herr_t H5Aget_info_by_name(hid_t loc, const char* oname, const char* name, H5A_info_t* ai, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP o = nodeAt(loc, oname, f, e);
    Attr a;
    if (!findAttr(*o, name, a)) {
        fail("attribute '%s' not found", name);
    }
    ainfo(a, ai);
    return 0;
    H5_END(-1)
}
herr_t H5Aget_info_by_idx(hid_t loc, const char* oname, H5_index_t it, H5_iter_order_t ord, hsize_t n, H5A_info_t* ai, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP o = nodeAt(loc, oname, f, e);
    std::vector<Attr> v = attrsOrdered(*o, it, ord);
    if (n >= v.size()) {
        fail("attribute index out of range");
    }
    ainfo(v[(size_t)n], ai);
    return 0;
    H5_END(-1)
}
int H5Aget_num_attrs(hid_t loc) {
    H5_TRY
    File* f;
    NodeP n;
    locOf(loc, f, n);
    return (int)listAttrs(*n).size();
    H5_END(-1)
}
hsize_t H5Aget_storage_size(hid_t id) {
    H5_TRY
    return attrOf(attrEnt(id)).data.size();
    H5_END(0)
}
static herr_t aiter(hid_t loc, const char* oname, H5_index_t it, H5_iter_order_t ord, hsize_t* idx, H5A_operator2_t op, void* data) {
    File* f;
    Ent* e;
    NodeP o = nodeAt(loc, oname, f, e);
    std::vector<Attr> v = attrsOrdered(*o, it, ord);
    hid_t obj = loc;
    bool opened = false;
    if (oname && *oname && strcmp(oname, ".")) {
        obj = openNode(e->file, o, joinPath(e->path, oname));
        opened = true;
    }
    hsize_t i = idx ? *idx : 0;
    herr_t r = 0;
    for (; i < v.size(); i++) {
        H5A_info_t ai;
        ainfo(v[(size_t)i], &ai);
        r = op(obj, v[(size_t)i].name.c_str(), &ai, data);
        if (r) {
            i++;
            break;
        }
    }
    if (idx) {
        *idx = i;
    }
    if (opened) {
        release(obj);
    }
    return r;
}
herr_t H5Aiterate2(hid_t loc, H5_index_t it, H5_iter_order_t ord, hsize_t* idx, H5A_operator2_t op, void* data) {
    H5_TRY
    return aiter(loc, nullptr, it, ord, idx, op, data);
    H5_END(-1)
}
herr_t H5Aiterate_by_name(hid_t loc, const char* oname, H5_index_t it, H5_iter_order_t ord, hsize_t* idx, H5A_operator2_t op, void* data, hid_t) {
    H5_TRY
    return aiter(loc, oname, it, ord, idx, op, data);
    H5_END(-1)
}
struct A1 {
    H5A_operator1_t op;
    void* data;
};
static herr_t a1thunk(hid_t loc, const char* name, const H5A_info_t*, void* d) {
    A1* a = (A1*)d;
    return a->op(loc, name, a->data);
}
herr_t H5Aiterate1(hid_t loc, unsigned* num, H5A_operator1_t op, void* data) {
    H5_TRY
    A1 a = {op, data};
    hsize_t i = num ? *num : 0;
    herr_t r = aiter(loc, nullptr, H5_INDEX_CRT_ORDER, H5_ITER_NATIVE, &i, a1thunk, &a);
    if (num) {
        *num = (unsigned)i;
    }
    return r;
    H5_END(-1)
}
herr_t H5Adelete_by_name(hid_t loc, const char* oname, const char* name, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP o = nodeAt(loc, oname, f, e);
    if (!f->rw) {
        fail("no write intent on file");
    }
    if (!delAttr(*o, name)) {
        fail("attribute '%s' not found", name);
    }
    return 0;
    H5_END(-1)
}
herr_t H5Adelete(hid_t loc, const char* name) {
    return H5Adelete_by_name(loc, ".", name, H5P_DEFAULT);
}
herr_t H5Adelete_by_idx(hid_t loc, const char* oname, H5_index_t it, H5_iter_order_t ord, hsize_t n, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP o = nodeAt(loc, oname, f, e);
    std::vector<Attr> v = attrsOrdered(*o, it, ord);
    if (n >= v.size()) {
        fail("attribute index out of range");
    }
    delAttr(*o, v[(size_t)n].name);
    return 0;
    H5_END(-1)
}
htri_t H5Aexists_by_name(hid_t loc, const char* oname, const char* name, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP o = nodeAt(loc, oname, f, e);
    Attr a;
    return findAttr(*o, name, a) ? 1 : 0;
    H5_END(-1)
}
htri_t H5Aexists(hid_t obj, const char* name) {
    return H5Aexists_by_name(obj, ".", name, H5P_DEFAULT);
}
herr_t H5Arename_by_name(hid_t loc, const char* oname, const char* from, const char* to, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP o = nodeAt(loc, oname, f, e);
    Attr a, b;
    if (!findAttr(*o, from, a)) {
        fail("attribute '%s' not found", from);
    }
    if (findAttr(*o, to, b)) {
        fail("attribute '%s' already exists", to);
    }
    delAttr(*o, from);
    a.name = to;
    putAttr(*o, a);
    return 0;
    H5_END(-1)
}
herr_t H5Arename(hid_t loc, const char* from, const char* to) {
    return H5Arename_by_name(loc, ".", from, to, H5P_DEFAULT);
}

/* ================================================================ H5L */
static void putLink(hid_t loc, const char* name, Link l, hid_t lcpl, File* target = nullptr) {
    File* f;
    Ent* e;
    std::string leaf;
    NodeP parent = parentOf(loc, name, leaf, f, e, plOf(lcpl).mkparents);
    if (!f->rw) {
        fail("no write intent on file");
    }
    if (target && target != f) {
        fail("hard links cannot span files");
    }
    l.name = leaf;
    l.cset = (u8)plOf(lcpl).cset;
    addLink(*parent, l);
}
herr_t H5Lcreate_hard(hid_t cloc, const char* cname, hid_t dloc, const char* dname, hid_t lcpl, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP t = nodeAt(cloc, cname, f, e);
    Link l;
    l.addr = t->addr;
    putLink(dloc == H5L_SAME_LOC ? cloc : dloc, dname, l, lcpl, f);
    return 0;
    H5_END(-1)
}
herr_t H5Lcreate_soft(const char* target, hid_t loc, const char* name, hid_t lcpl, hid_t) {
    H5_TRY
    Link l;
    l.kind = 1;
    l.target = target;
    putLink(loc, name, l, lcpl);
    return 0;
    H5_END(-1)
}
herr_t H5Lcreate_external(const char* file, const char* obj, hid_t loc, const char* name, hid_t lcpl, hid_t) {
    H5_TRY
    Link l;
    l.kind = 64;
    l.extfile = file;
    l.target = obj;
    putLink(loc, name, l, lcpl);
    return 0;
    H5_END(-1)
}
herr_t H5Ldelete(hid_t loc, const char* name, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    std::string leaf;
    NodeP p = parentOf(loc, name, leaf, f, e);
    if (!f->rw) {
        fail("no write intent on file");
    }
    if (!delLink(*p, leaf)) {
        fail("link '%s' doesn't exist", name);
    }
    return 0;
    H5_END(-1)
}
herr_t H5Ldelete_by_idx(hid_t loc, const char* gname, H5_index_t it, H5_iter_order_t ord, hsize_t n, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP g = nodeAt(loc, gname, f, e);
    std::vector<Link> v = linksOrdered(*g, it, ord);
    if (n >= v.size()) {
        fail("index out of range");
    }
    delLink(*g, v[(size_t)n].name);
    return 0;
    H5_END(-1)
}
htri_t H5Lexists(hid_t loc, const char* name, hid_t) {
    H5_TRY
    if (!strcmp(name, "/") || !strcmp(name, ".")) {
        return 1;
    }
    File* f;
    NodeP n;
    locOf(loc, f, n);
    std::string p = name;
    NodeP cur = p[0] == '/' ? f->node(f->root) : n;
    size_t i = 0;
    while (i < p.size()) {
        while (i < p.size() && p[i] == '/') {
            i++;
        }
        if (i >= p.size()) {
            break;
        }
        size_t j = p.find('/', i);
        if (j == std::string::npos) {
            j = p.size();
        }
        std::string c = p.substr(i, j - i);
        i = j;
        if (c == ".") {
            continue;
        }
        Link l;
        const bool last = p.find_first_not_of('/', i) == std::string::npos;
        const bool there = cur->kind() == N_GROUP && findLink(*cur, c, l);
        if (last) {
            return there;
        }
        if (!there) {               // only the last link may be missing
            fail("'%s' does not exist", p.substr(0, j).c_str());
        }
        cur = walk(cur->f, cur, c);
    }
    return 1;
    H5_END(-1)
}
herr_t H5Lget_info(hid_t loc, const char* name, H5L_info_t* li, hid_t) {
    H5_TRY
    File* f;
    Link l;
    if (!getLink(loc, name, l, f)) {
        fail("link '%s' doesn't exist", name);
    }
    linkinfo(l, li);
    return 0;
    H5_END(-1)
}
herr_t H5Lget_info_by_idx(hid_t loc, const char* gname, H5_index_t it, H5_iter_order_t ord, hsize_t n, H5L_info_t* li, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP g = nodeAt(loc, gname, f, e);
    std::vector<Link> v = linksOrdered(*g, it, ord);
    if (n >= v.size()) {
        fail("index out of range");
    }
    linkinfo(v[(size_t)n], li);
    return 0;
    H5_END(-1)
}
ssize_t H5Lget_name_by_idx(hid_t loc, const char* gname, H5_index_t it, H5_iter_order_t ord, hsize_t n, char* name, size_t size, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP g = nodeAt(loc, gname, f, e);
    std::vector<Link> v = linksOrdered(*g, it, ord);
    if (n >= v.size()) {
        fail("index out of range");
    }
    return putName(v[(size_t)n].name, name, size);
    H5_END(-1)
}
static void linkval(const Link& l, void* buf, size_t size) {
    Bytes v;
    if (l.kind == 1) {
        v.assign(l.target.begin(), l.target.end());
        v.push_back(0);
    } else if (l.kind == 64) {
        v.push_back(0);
        v.insert(v.end(), l.extfile.begin(), l.extfile.end());
        v.push_back(0);
        v.insert(v.end(), l.target.begin(), l.target.end());
        v.push_back(0);
    } else {
        fail("hard links have no value");
    }
    if (buf && size) {
        memcpy(buf, v.data(), std::min(size, v.size()));
        if (l.kind == 1 && size < v.size()) {
            ((char*)buf)[size - 1] = 0;
        }
    }
}
herr_t H5Lget_val(hid_t loc, const char* name, void* buf, size_t size, hid_t) {
    H5_TRY
    File* f;
    Link l;
    if (!getLink(loc, name, l, f)) {
        fail("link '%s' doesn't exist", name);
    }
    linkval(l, buf, size);
    return 0;
    H5_END(-1)
}
herr_t H5Lget_val_by_idx(hid_t loc, const char* gname, H5_index_t it, H5_iter_order_t ord, hsize_t n, void* buf, size_t size, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP g = nodeAt(loc, gname, f, e);
    std::vector<Link> v = linksOrdered(*g, it, ord);
    if (n >= v.size()) {
        fail("index out of range");
    }
    linkval(v[(size_t)n], buf, size);
    return 0;
    H5_END(-1)
}
herr_t H5Lunpack_elink_val(const void* v, size_t n, unsigned* flags, const char** file, const char** obj) {
    H5_TRY
    const char* p = (const char*)v;
    if (n < 3) {
        fail("invalid external link value");
    }
    if (flags) {
        *flags = (unsigned)(p[0] & 0x0f);
    }
    if (file) {
        *file = p + 1;
    }
    if (obj) {
        *obj = p + 1 + strlen(p + 1) + 1;
    }
    return 0;
    H5_END(-1)
}
static herr_t literate(hid_t gid, Node& g, H5_index_t it, H5_iter_order_t ord, hsize_t* idx, H5L_iterate_t op, void* data) {
    std::vector<Link> v = linksOrdered(g, it, ord);
    hsize_t i = idx ? *idx : 0;
    herr_t r = 0;
    for (; i < v.size(); i++) {
        H5L_info_t li;
        linkinfo(v[(size_t)i], &li);
        r = op(gid, v[(size_t)i].name.c_str(), &li, data);
        if (r) {
            i++;
            break;
        }
    }
    if (idx) {
        *idx = i;
    }
    return r;
}
herr_t H5Literate(hid_t gid, H5_index_t it, H5_iter_order_t ord, hsize_t* idx, H5L_iterate_t op, void* data) {
    H5_TRY
    File* f;
    NodeP n;
    locOf(gid, f, n);
    return literate(gid, *n, it, ord, idx, op, data);
    H5_END(-1)
}
herr_t H5Literate_by_name(hid_t loc, const char* gname, H5_index_t it, H5_iter_order_t ord, hsize_t* idx, H5L_iterate_t op, void* data, hid_t) {
    H5_TRY
    hid_t g = H5Gopen2(loc, gname, H5P_DEFAULT);
    if (g < 0) {
        return -1;
    }
    File* f;
    NodeP n;
    locOf(g, f, n);
    herr_t r;
    try {
        r = literate(g, *n, it, ord, idx, op, data);
    } catch (...) {
        release(g);
        throw;
    }
    release(g);
    return r;
    H5_END(-1)
}
static herr_t lvisit(hid_t gid, File* f, NodeP g, const std::string& prefix, H5_index_t it, H5_iter_order_t ord,
                     H5L_iterate_t op, void* data, std::set<u64>& seen) {
    std::vector<Link> v = linksOrdered(*g, it, ord);
    for (size_t i = 0; i < v.size(); i++) {
        std::string p = prefix.empty() ? v[i].name : prefix + "/" + v[i].name;
        H5L_info_t li;
        linkinfo(v[i], &li);
        herr_t r = op(gid, p.c_str(), &li, data);
        if (r) {
            return r;
        }
        if (v[i].kind == 0 && !seen.count(v[i].addr)) {
            seen.insert(v[i].addr);
            NodeP c = f->node(v[i].addr);
            if (c->kind() == N_GROUP) {
                r = lvisit(gid, f, c, p, it, ord, op, data, seen);
                if (r) {
                    return r;
                }
            }
        }
    }
    return 0;
}
herr_t H5Lvisit(hid_t gid, H5_index_t it, H5_iter_order_t ord, H5L_iterate_t op, void* data) {
    H5_TRY
    File* f;
    NodeP n;
    locOf(gid, f, n);
    std::set<u64> seen;
    seen.insert(n->addr);
    return lvisit(gid, f, n, "", it, ord, op, data, seen);
    H5_END(-1)
}
herr_t H5Lvisit_by_name(hid_t loc, const char* gname, H5_index_t it, H5_iter_order_t ord, H5L_iterate_t op, void* data, hid_t) {
    H5_TRY
    hid_t g = H5Gopen2(loc, gname, H5P_DEFAULT);
    if (g < 0) {
        return -1;
    }
    herr_t r = H5Lvisit(g, it, ord, op, data);
    release(g);
    return r;
    H5_END(-1)
}
static herr_t lmove(hid_t sloc, const char* src, hid_t dloc, const char* dst, hid_t lcpl, bool keep) {
    File* f;
    Ent* e;
    std::string leaf;
    NodeP sp = parentOf(sloc, src, leaf, f, e);
    Link l;
    if (!findLink(*sp, leaf, l)) {
        fail("link '%s' doesn't exist", src);
    }
    if (!keep) {
        delLink(*sp, leaf);
    }
    try {
        putLink(dloc == H5L_SAME_LOC ? sloc : dloc, dst, l, lcpl);
    } catch (...) {
        if (!keep) {
            addLink(*sp, l);
        }
        throw;
    }
    return 0;
}
herr_t H5Lmove(hid_t sloc, const char* src, hid_t dloc, const char* dst, hid_t lcpl, hid_t) {
    H5_TRY
    return lmove(sloc, src, dloc, dst, lcpl, false);
    H5_END(-1)
}
herr_t H5Lcopy(hid_t sloc, const char* src, hid_t dloc, const char* dst, hid_t lcpl, hid_t) {
    H5_TRY
    return lmove(sloc, src, dloc, dst, lcpl, true);
    H5_END(-1)
}
htri_t H5Lis_registered(int id) {
    return id == 0 || id == 1 || id == 64;
}

/* ================================================================ H5O */
hid_t H5Oopen(hid_t loc, const char* name, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = nodeAt(loc, name, f, e);
    return openNode(e->file, n, joinPath(e->path, name));
    H5_END(-1)
}
hid_t H5Oopen_by_addr(hid_t loc, haddr_t addr) {
    H5_TRY
    File* f;
    NodeP n;
    Ent& e = locOf(loc, f, n);
    NodeP t = f->node(addr);
    return openNode(e.file, t, pathOf(f, addr));
    H5_END(-1)
}
hid_t H5Oopen_by_idx(hid_t loc, const char* gname, H5_index_t it, H5_iter_order_t ord, hsize_t n, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP g = nodeAt(loc, gname, f, e);
    std::vector<Link> v = linksOrdered(*g, it, ord);
    if (n >= v.size()) {
        fail("index out of range");
    }
    std::string p = joinPath(joinPath(e->path, gname), v[(size_t)n].name);
    return openNode(e->file, walk(f, g, v[(size_t)n].name), p);
    H5_END(-1)
}
herr_t H5Oclose(hid_t id) {
    H5_TRY
    int k = kindOf(id);
    if (k != NH5_GROUP && k != NH5_DATASET && k != NH5_TYPE) {
        fail("not an object identifier");
    }
    release(id);
    return 0;
    H5_END(-1)
}
htri_t H5Oexists_by_name(hid_t loc, const char* name, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    fileOf(loc);
    try {
        nodeAt(loc, name, f, e);
        return 1;
    } catch (Error&) {
        return 0;
    }
    H5_END(-1)
}
herr_t H5Oget_info(hid_t id, H5O_info_t* oi) {
    H5_TRY
    File* f;
    NodeP n;
    if (kindOf(id) == NH5_TYPE && !ent(id)->node) {
        fail("datatype is not committed");
    }
    locOf(id, f, n);
    objinfo(f, *n, oi);
    return 0;
    H5_END(-1)
}
herr_t H5Oget_info2(hid_t id, H5O_info_t* oi, unsigned) {
    return H5Oget_info(id, oi);
}
herr_t H5Oget_info_by_name(hid_t loc, const char* name, H5O_info_t* oi, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = nodeAt(loc, name, f, e);
    objinfo(f, *n, oi);
    return 0;
    H5_END(-1)
}
herr_t H5Oget_info_by_name2(hid_t loc, const char* name, H5O_info_t* oi, unsigned, hid_t l) {
    return H5Oget_info_by_name(loc, name, oi, l);
}
herr_t H5Oget_info_by_idx(hid_t loc, const char* gname, H5_index_t it, H5_iter_order_t ord, hsize_t n, H5O_info_t* oi, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP g = nodeAt(loc, gname, f, e);
    std::vector<Link> v = linksOrdered(*g, it, ord);
    if (n >= v.size()) {
        fail("index out of range");
    }
    objinfo(f, *walk(f, g, v[(size_t)n].name), oi);
    return 0;
    H5_END(-1)
}
herr_t H5Olink(hid_t obj, hid_t nloc, const char* nname, hid_t lcpl, hid_t) {
    H5_TRY
    File* f;
    NodeP n;
    locOf(obj, f, n);
    Link l;
    l.addr = n->addr;
    putLink(nloc, nname, l, lcpl);
    return 0;
    H5_END(-1)
}

/* deep copy of an object (and, for groups, everything below it) */
static NodeP copyNode(File* sf, NodeP src, File* df, unsigned flags, std::map<u64, u64>& done);
static Attr copyAttr(File* sf, const Attr& a, File* df) {
    if (sf == df || !a.type->hasvlen()) {
        Attr b = a;
        if (sf != df) {
            b.type = TypeP(new Type(*a.type));
            b.type->named = UNDEF;
        }
        return b;
    }
    TypeP mt = memLayout(a.type);
    size_t n = (size_t)a.shape.npoints();
    Bytes tmp(n * mt->size, 0);
    Conv r;
    r.f = sf;
    r.srcfile = true;
    r.run(*a.type, a.data.data(), *mt, tmp.data(), n);
    Attr b = a;
    b.type = TypeP(new Type(*a.type));
    b.type->named = UNDEF;
    b.data.assign(a.data.size(), 0);
    Conv w;
    w.f = df;
    w.dstfile = true;
    w.run(*mt, tmp.data(), *b.type, b.data.data(), n);
    reclaim(*mt, tmp.data(), n);
    return b;
}
static NodeP copyNode(File* sf, NodeP src, File* df, unsigned flags, std::map<u64, u64>& done) {
    auto it = done.find(src->addr);
    if (it != done.end()) {
        return df->node(it->second);
    }
    NodeP out;
    switch (src->kind()) {
        case N_GROUP: {
            out = df->newNode(160);
            makeGroup(*out);
            done[src->addr] = out->addr;
            if (!(flags & H5O_COPY_SHALLOW_HIERARCHY_FLAG) || done.size() == 1) {
                std::vector<Link> v = listLinks(*src);
                for (size_t i = 0; i < v.size(); i++) {
                    Link l = v[i];
                    l.corder = -1;
                    if (l.kind == 0) {
                        l.addr = copyNode(sf, sf->node(l.addr), df, flags | ((flags & H5O_COPY_SHALLOW_HIERARCHY_FLAG) ? 0x8000 : 0), done)->addr;
                    } else if (l.kind == 1 && (flags & H5O_COPY_EXPAND_SOFT_LINK_FLAG)) {
                        try {
                            l.kind = 0;
                            NodeP t = walk(sf, src, v[i].target);
                            if (t->f != sf) {
                                fail("leads to another file");
                            }
                            l.addr = copyNode(sf, t, df, flags, done)->addr;
                        } catch (Error&) {
                            l = v[i];
                        }
                    }
                    addLink(*out, l);
                }
            }
            break;
        }
        case N_DATASET: {
            DatasetP d = datasetOf(sf, src);
            DCreate opt;
            const bool doc = inDocument(*d), raw = !doc && !df->jw;     // raw: both store chunks the same way
            if (!d->node->jd || d->node->jd->chunked) {
                opt.layout = d->st.cls;
                opt.chunk = d->st.cdims;
            }
            for (size_t i = 0; i < d->filters.size(); i++) {
                Filter z = d->filters[i];
                if (doc && !df->jw && z.id == 32015) {      // what every HDF5 library can read
                    const u32 level = z.cd.empty() ? 3 : z.cd[0];
                    z.id = 1;
                    z.name = "deflate";
                    z.cd.assign(1, level <= 3 ? 2 : level <= 5 ? 6 : 9);
                }
                if (raw || df->jw || filterAvail(z.id)) {
                    opt.filters.push_back(z);
                }
            }
            opt.rawfilters = true;
            opt.vmaps = d->vmaps;
            if (d->fillset && !d->fill.empty()) {
                opt.fill = d->fill;
                opt.filltype = d->ftype;
            }
            TypeP ft = d->ftype;
            TypeP mt = memLayout(ft);
            if (ft->named != UNDEF && sf != df) {
                mt = TypeP(new Type(*mt));
                mt->named = UNDEF;
            }
            if (ft->named != UNDEF && sf == df) {
                mt = TypeP(new Type(*mt));
                mt->named = ft->named;
                mt->nfile = df;
            }
            NodeP dn;
            DatasetP nd = createDataset(df, mt, d->space, opt, dn);
            done[src->addr] = dn->addr;
            if (d->space.npoints() && d->st.cls != 3) {      // a virtual dataset stays one
                if (raw && d->st.cls == 2 && !ft->hasvlen()) {      // raw chunk copy
                    d->loadChunks();
                    d->syncChunks();
                    for (auto c = d->chunks.begin(); c != d->chunks.end(); ++c) {
                        Bytes b(c->second.size);
                        sf->read(c->second.addr, b.data(), b.size());
                        Chunk k;
                        k.addr = df->alloc(b.size());
                        k.size = b.size();
                        k.mask = d->chunkMask(c->first, c->second);
                        df->write(k.addr, b.data(), b.size());
                        nd->chunks[c->first] = k;
                    }
                    nd->idirty = true;
                } else {
                    Shape all = extentOf(d->space);
                    Bytes b((size_t)(d->space.npoints() * mt->size), 0);
                    d->read(*mt, all, all, b.data());
                    nd->write(*mt, all, all, b.data());
                    reclaim(*mt, b.data(), (size_t)d->space.npoints());
                }
            }
            out = dn;
            break;
        }
        case N_TYPE: {
            if (df->jw) {
                fail("a JData file cannot hold named types");
            }
            Msg* m = src->find(M_DTYPE);
            out = df->newNode(m->data.size() + 64);
            out->add(M_DTYPE, m->data, m->flags);
            done[src->addr] = out->addr;
            break;
        }
        default:
            fail("cannot copy an object of unknown type");
    }
    if (!(flags & H5O_COPY_WITHOUT_ATTR_FLAG)) {
        std::vector<Attr> v = listAttrs(*src);
        for (size_t i = 0; i < v.size(); i++) {
            putAttr(*out, copyAttr(sf, v[i], df));
        }
    }
    if (Msg* c = src->find(M_COMMENT)) {
        out->add(M_COMMENT, c->data);
    }
    return out;
}
herr_t H5Ocopy(hid_t sloc, const char* sname, hid_t dloc, const char* dname, hid_t ocpypl, hid_t lcpl) {
    H5_TRY
    File* sf;
    Ent* e;
    NodeP src = nodeAt(sloc, sname, sf, e);
    File* df;
    Ent* de;
    std::string leaf;
    NodeP parent = parentOf(dloc, dname, leaf, df, de, plOf(lcpl).mkparents);
    if (!df->rw) {
        fail("no write intent on destination file");
    }
    Link d;
    if (findLink(*parent, leaf, d)) {
        fail("destination '%s' already exists", dname);
    }
    std::map<u64, u64> done;
    NodeP n = copyNode(sf, src, df, plOf(ocpypl).copyflags, done);
    Link l;
    l.name = leaf;
    l.addr = n->addr;
    addLink(*parent, l);
    return 0;
    H5_END(-1)
}
static herr_t ovisit(hid_t oid, File* f, NodeP n, H5_index_t it, H5_iter_order_t ord, H5O_iterate_t op, void* data) {
    std::set<u64> seen;
    seen.insert(n->addr);
    H5O_info_t oi;
    objinfo(f, *n, &oi);
    herr_t r = op(oid, ".", &oi, data);
    if (r) {
        return r;
    }
    std::function<herr_t(NodeP, const std::string&)> rec = [&](NodeP g, const std::string & pre) -> herr_t {
        std::vector<Link> v = linksOrdered(*g, it, ord);
        for (size_t i = 0; i < v.size(); i++) {
            if (v[i].kind != 0 || seen.count(v[i].addr)) {
                continue;
            }
            seen.insert(v[i].addr);
            std::string p = pre.empty() ? v[i].name : pre + "/" + v[i].name;
            NodeP c = f->node(v[i].addr);
            H5O_info_t ci;
            objinfo(f, *c, &ci);
            herr_t rr = op(oid, p.c_str(), &ci, data);
            if (rr) {
                return rr;
            }
            if (c->kind() == N_GROUP) {
                rr = rec(c, p);
                if (rr) {
                    return rr;
                }
            }
        }
        return 0;
    };
    if (n->kind() == N_GROUP) {
        return rec(n, "");
    }
    return 0;
}
herr_t H5Ovisit(hid_t oid, H5_index_t it, H5_iter_order_t ord, H5O_iterate_t op, void* data) {
    H5_TRY
    File* f;
    NodeP n;
    locOf(oid, f, n);
    return ovisit(oid, f, n, it, ord, op, data);
    H5_END(-1)
}
herr_t H5Ovisit2(hid_t oid, H5_index_t it, H5_iter_order_t ord, H5O_iterate_t op, void* data, unsigned) {
    return H5Ovisit(oid, it, ord, op, data);
}
herr_t H5Ovisit_by_name(hid_t loc, const char* name, H5_index_t it, H5_iter_order_t ord, H5O_iterate_t op, void* data, hid_t) {
    H5_TRY
    hid_t o = H5Oopen(loc, name, H5P_DEFAULT);
    if (o < 0) {
        return -1;
    }
    herr_t r = H5Ovisit(o, it, ord, op, data);
    release(o);
    return r;
    H5_END(-1)
}
static herr_t setComment(hid_t loc, const char* name, const char* c) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = nodeAt(loc, name, f, e);
    if (!f->rw) {
        fail("no write intent on file");
    }
    n->drop(M_COMMENT);
    if (c && *c) {
        Bytes b((const u8*)c, (const u8*)c + strlen(c) + 1);
        n->add(M_COMMENT, b);
    }
    n->dirty = true;
    return 0;
    H5_END(-1)
}
herr_t H5Oset_comment_by_name(hid_t loc, const char* name, const char* c, hid_t) {
    return setComment(loc, name, c);
}
herr_t H5Oset_comment(hid_t obj, const char* c) {
    return setComment(obj, ".", c);
}
ssize_t H5Oget_comment_by_name(hid_t loc, const char* name, char* buf, size_t size, hid_t) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = nodeAt(loc, name, f, e);
    Msg* m = n->find(M_COMMENT);
    std::string s = m ? std::string((const char*)m->data.data(), strnlen((const char*)m->data.data(), m->data.size())) : "";
    return putName(s, buf, size);
    H5_END(-1)
}
ssize_t H5Oget_comment(hid_t obj, char* buf, size_t size) {
    return H5Oget_comment_by_name(obj, ".", buf, size, H5P_DEFAULT);
}
static herr_t refcount(hid_t id, int delta) {
    File* f;
    NodeP n;
    locOf(id, f, n);
    if (!f->rw) {
        fail("no write intent on file");
    }
    n->setRefs((u32)std::max<i64>(0, (i64)n->refs() + delta));
    return 0;
}
herr_t H5Oincr_refcount(hid_t id) {
    H5_TRY
    return refcount(id, 1);
    H5_END(-1)
}
herr_t H5Odecr_refcount(hid_t id) {
    H5_TRY
    return refcount(id, -1);
    H5_END(-1)
}
herr_t H5Oflush(hid_t id) {
    return H5Fflush(id, H5F_SCOPE_LOCAL);
}
herr_t H5Orefresh(hid_t id) {
    H5_TRY
    fileOf(id);
    return 0;
    H5_END(-1)
}

/* ================================================================ H5I */
H5I_type_t H5Iget_type(hid_t id) {
    if (id <= 0) {
        return H5I_BADID;
    }
    int top = (int)(id >> 40);
    if ((top == 9 || top == 10 || top == 8 || top == 11) && (id & 0xffffffffffLL) <= 0xffff) {
        return top == 8 ? H5I_VFL : (H5I_type_t)top;
    }
    int k = kindOf(id);
    return k < 0 ? H5I_BADID : (H5I_type_t)k;
}
ssize_t H5Iget_name(hid_t id, char* name, size_t size) {
    H5_TRY
    Ent* e = ent(id);
    fileOf(id);
    std::string p = e->path;
    if (p.empty() && e->node && e->file) {
        p = pathOf(e->file.get(), e->node->addr);
    }
    if (e->kind == NH5_FILE) {
        p = "/";
    }
    return putName(p, name, size);
    H5_END(-1)
}
hid_t H5Iget_file_id(hid_t id) {
    H5_TRY
    Ent* e = ent(id);
    if (!e->file) {
        fail("identifier has no file");
    }
    Ent fe;
    fe.file = e->file;
    fe.path = "/";
    fe.intent = e->file->rw;
    return newId(NH5_FILE, fe);
    H5_END(-1)
}
int H5Iinc_ref(hid_t id) {
    H5_TRY
    Ent* e = ent(id);
    return ++e->refc;
    H5_END(-1)
}
int H5Idec_ref(hid_t id) {
    H5_TRY
    return release(id);
    H5_END(-1)
}
int H5Iget_ref(hid_t id) {
    H5_TRY
    if (valid(id) && kindOf(id) == NH5_TYPE && (id & 0xffffffffffLL) < 0x10000) {
        return 1;
    }
    return ent(id)->refc;
    H5_END(-1)
}
htri_t H5Iis_valid(hid_t id) {
    if (H5Iget_type(id) == H5I_GENPROP_CLS || H5Iget_type(id) == H5I_GENPROP_LST) {
        if ((id & 0xffffffffffLL) <= 0xffff) {
            return 0;
        }
    }
    if (H5Iget_type(id) == H5I_DATATYPE && (id & 0xffffffffffLL) < 0x10000) {
        return 0;                   // the predefined ones belong to the library
    }
    return valid(id) ? 1 : 0;
}

/* ================================================================ H5P */
static const char* PCNAME[] = {"", "root", "object create", "file create", "file access", "dataset create",
                               "dataset access", "data transfer", "file mount", "group create", "group access",
                               "datatype create", "datatype access", "string create", "attribute create",
                               "object copy", "link create", "link access", "attribute access"
                              };
hid_t H5Pcreate(hid_t cls) {
    H5_TRY
    if ((cls >> 40) != 9) {
        fail("not a property list class");
    }
    int k = (int)(cls & 0xffff);
    if (k < 1 || k > 18) {
        fail("unknown property list class");
    }
    return newPL(k);
    H5_END(-1)
}
herr_t H5Pclose(hid_t id) {
    H5_TRY
    if (id == H5P_DEFAULT || (id >> 40) == 9 || ((id >> 40) == 10 && (id & 0xffffffffffLL) <= 0xffff)) {
        return 0;
    }
    ent(id, NH5_PROPS);
    release(id);
    return 0;
    H5_END(-1)
}
hid_t H5Pcopy(hid_t id) {
    H5_TRY
    if ((id >> 40) == 10 && (id & 0xffffffffffLL) <= 0xffff) {
        return newPL((int)(id & 0xffff));
    }
    const PList& p = plOf(id);
    return newPL(p.cls, &p);
    H5_END(-1)
}
hid_t H5Pget_class(hid_t id) {
    H5_TRY
    return NH5_PC(pclassOf(id));
    H5_END(-1)
}
static int classOf(hid_t cls) {
    const int k = (int)(cls & 0xffff);
    if ((cls >> 40) != 9 || k < 1 || k > 18) {
        fail("not a property list class");
    }
    return k;
}
char* H5Pget_class_name(hid_t cls) {
    H5_TRY
    const int k = classOf(cls);
    char* s = (char*)malloc(strlen(PCNAME[k]) + 1);
    strcpy(s, PCNAME[k]);
    return s;
    H5_END(nullptr)
}
hid_t H5Pget_class_parent(hid_t id) {
    H5_TRY
    classOf(id);
    return H5P_ROOT;
    H5_END(-1)
}
htri_t H5Pequal(hid_t a, hid_t b) {
    H5_TRY
    return pclassOf(a) == pclassOf(b) && sameList(plOf(a), plOf(b));
    H5_END(-1)
}
htri_t H5Pisa_class(hid_t pl, hid_t cls) {
    H5_TRY
    return pclassOf(pl) == (int)(cls & 0xffff);
    H5_END(-1)
}
herr_t H5Pclose_class(hid_t id) {
    H5_TRY
    classOf(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_userblock(hid_t id, hsize_t size) {
    H5_TRY
    if (size && (size < 512 || (size & (size - 1)))) {
        fail("userblock size must be 0 or a power of two >= 512");
    }
    plMut(id).userblock = size;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_userblock(hid_t id, hsize_t* size) {
    H5_TRY
    *size = plOf(id).userblock;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_sizes(hid_t id, size_t a, size_t s) {
    H5_TRY
    if ((a && a != 8) || (s && s != 8)) {
        fail("NeoH5 writes 8-byte offsets and lengths only");
    }
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pget_sizes(hid_t id, size_t* a, size_t* s) {
    H5_TRY
    const PList& p = plOf(id);
    if (a) {
        *a = p.sizes_o;
    }
    if (s) {
        *s = p.sizes_l;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Pset_sym_k(hid_t id, unsigned ik, unsigned lk) {
    H5_TRY
    PList& p = plMut(id);
    if (ik) {
        p.symk_i = ik;
    }
    if (lk) {
        p.symk_l = lk;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Pget_sym_k(hid_t id, unsigned* ik, unsigned* lk) {
    H5_TRY
    const PList& p = plOf(id);
    if (ik) {
        *ik = p.symk_i;
    }
    if (lk) {
        *lk = p.symk_l;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Pset_istore_k(hid_t id, unsigned ik) {
    H5_TRY
    plMut(id).istorek = ik;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_istore_k(hid_t id, unsigned* ik) {
    H5_TRY
    *ik = plOf(id).istorek;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_version(hid_t id, unsigned* boot, unsigned* fl, unsigned* st, unsigned* sh) {
    H5_TRY
    plOf(id);
    if (boot) {
        *boot = 2;
    }
    if (fl) {
        *fl = 0;
    }
    if (st) {
        *st = 0;
    }
    if (sh) {
        *sh = 0;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Pset_shared_mesg_nindexes(hid_t id, unsigned n) {
    H5_TRY
    if (n) {
        fail("shared object header messages are not supported");
    }
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_file_space_strategy(hid_t id, H5F_fspace_strategy_t, hbool_t, hsize_t) {
    H5_TRY
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_fapl_sec2(hid_t id) {
    H5_TRY
    plMut(id).driver = 0;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_fapl_stdio(hid_t id) {
    H5_TRY
    plMut(id).driver = 2;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_fapl_core(hid_t id, size_t inc, hbool_t backing) {
    H5_TRY
    PList& p = plMut(id);
    p.driver = 1;
    p.core_inc = inc;
    p.core_backing = backing;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_fapl_core(hid_t id, size_t* inc, hbool_t* backing) {
    H5_TRY
    const PList& p = plOf(id);
    if (inc) {
        *inc = p.core_inc;
    }
    if (backing) {
        *backing = p.core_backing;
    }
    return 0;
    H5_END(-1)
}
hid_t H5Pget_driver(hid_t id) {
    H5_TRY
    int d = plOf(id).driver;
    return d == 1 ? H5FD_CORE : (d == 2 ? H5FD_STDIO : H5FD_SEC2);
    H5_END(-1)
}
herr_t H5Pset_libver_bounds(hid_t id, H5F_libver_t lo, H5F_libver_t hi) {
    H5_TRY
    PList& p = plMut(id);
    p.libver_lo = lo;
    p.libver_hi = hi;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_libver_bounds(hid_t id, H5F_libver_t* lo, H5F_libver_t* hi) {
    H5_TRY
    const PList& p = plOf(id);
    if (lo) {
        *lo = (H5F_libver_t)p.libver_lo;
    }
    if (hi) {
        *hi = (H5F_libver_t)p.libver_hi;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Pset_fclose_degree(hid_t id, H5F_close_degree_t d) {
    H5_TRY
    plMut(id).fclose = d;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_fclose_degree(hid_t id, H5F_close_degree_t* d) {
    H5_TRY
    *d = (H5F_close_degree_t)plOf(id).fclose;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_cache(hid_t id, int, size_t ns, size_t nb, double w0) {
    H5_TRY
    PList& p = plMut(id);
    p.rdcc_nslots = ns;
    p.rdcc_nbytes = nb;
    p.rdcc_w0 = w0;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_cache(hid_t id, int* mdc, size_t* ns, size_t* nb, double* w0) {
    H5_TRY
    const PList& p = plOf(id);
    if (mdc) {
        *mdc = 0;
    }
    if (ns) {
        *ns = p.rdcc_nslots;
    }
    if (nb) {
        *nb = p.rdcc_nbytes;
    }
    if (w0) {
        *w0 = p.rdcc_w0;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Pset_chunk_cache(hid_t id, size_t ns, size_t nb, double w0) {
    return H5Pset_cache(id, 0, ns, nb, w0);
}
herr_t H5Pget_chunk_cache(hid_t id, size_t* ns, size_t* nb, double* w0) {
    return H5Pget_cache(id, nullptr, ns, nb, w0);
}
herr_t H5Pset_sieve_buf_size(hid_t id, size_t n) {
    H5_TRY
    plMut(id).sieve = n;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_sieve_buf_size(hid_t id, size_t* n) {
    H5_TRY
    *n = plOf(id).sieve;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_alignment(hid_t id, hsize_t th, hsize_t al) {
    H5_TRY
    PList& p = plMut(id);
    p.align_th = th;
    p.align = al;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_alignment(hid_t id, hsize_t* th, hsize_t* al) {
    H5_TRY
    const PList& p = plOf(id);
    if (th) {
        *th = p.align_th;
    }
    if (al) {
        *al = p.align;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Pset_meta_block_size(hid_t id, hsize_t) {
    H5_TRY
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pget_meta_block_size(hid_t id, hsize_t* n) {
    H5_TRY
    plOf(id);
    *n = 2048;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_small_data_block_size(hid_t id, hsize_t) {
    H5_TRY
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pget_small_data_block_size(hid_t id, hsize_t* n) {
    H5_TRY
    plOf(id);
    *n = 2048;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_gc_references(hid_t id, unsigned) {
    H5_TRY
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pget_gc_references(hid_t id, unsigned* g) {
    H5_TRY
    plOf(id);
    *g = 0;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_buffer(hid_t id, size_t n, void*, void*) {
    H5_TRY
    plMut(id).buffer = n;
    return 0;
    H5_END(-1)
}
size_t H5Pget_buffer(hid_t id, void** a, void** b) {
    H5_TRY
    if (a) {
        *a = nullptr;
    }
    if (b) {
        *b = nullptr;
    }
    return plOf(id).buffer;
    H5_END(0)
}
herr_t H5Pset_edc_check(hid_t id, H5Z_EDC_t) {
    H5_TRY
    plMut(id);
    return 0;
    H5_END(-1)
}
H5Z_EDC_t H5Pget_edc_check(hid_t id) {
    H5_TRY
    plOf(id);
    return H5Z_ENABLE_EDC;
    H5_END(H5Z_ERROR_EDC)
}
herr_t H5Pset_hyper_vector_size(hid_t id, size_t) {
    H5_TRY
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pget_hyper_vector_size(hid_t id, size_t* n) {
    H5_TRY
    plOf(id);
    *n = 1024;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_create_intermediate_group(hid_t id, unsigned c) {
    H5_TRY
    plMut(id).mkparents = c != 0;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_create_intermediate_group(hid_t id, unsigned* c) {
    H5_TRY
    *c = plOf(id).mkparents;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_char_encoding(hid_t id, H5T_cset_t c) {
    H5_TRY
    plMut(id).cset = c;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_char_encoding(hid_t id, H5T_cset_t* c) {
    H5_TRY
    *c = (H5T_cset_t)plOf(id).cset;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_nlinks(hid_t id, size_t) {
    H5_TRY
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pget_nlinks(hid_t id, size_t* n) {
    H5_TRY
    plOf(id);
    *n = 16;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_elink_prefix(hid_t id, const char*) {
    H5_TRY
    plMut(id);
    return 0;
    H5_END(-1)
}
static int orderFlags(unsigned f) {
    if (f > 3 || f == H5P_CRT_ORDER_INDEXED) {
        fail("creation order can be tracked, or tracked and indexed");
    }
    return (int)f;
}

herr_t H5Pset_link_creation_order(hid_t id, unsigned f) {
    H5_TRY
    PList& p = plMut(id);
    p.linkorder = orderFlags(f);
    return 0;
    H5_END(-1)
}
herr_t H5Pget_link_creation_order(hid_t id, unsigned* f) {
    H5_TRY
    *f = (unsigned)plOf(id).linkorder;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_attr_creation_order(hid_t id, unsigned f) {
    H5_TRY
    PList& p = plMut(id);
    p.dc.attrorder = orderFlags(f);
    return 0;
    H5_END(-1)
}
herr_t H5Pget_attr_creation_order(hid_t id, unsigned* f) {
    H5_TRY
    *f = (unsigned)plOf(id).dc.attrorder;
    return 0;
    H5_END(-1)
}
static void checkPhases(unsigned mc, unsigned md) {
    if (mc < md || mc > 65535) {
        fail("the largest compact number must be at least the smallest dense one, and fit 16 bits");
    }
}

herr_t H5Pset_link_phase_change(hid_t id, unsigned mc, unsigned md) {
    H5_TRY
    PList& p = plMut(id);
    checkPhases(mc, md);
    p.maxcompact = mc;
    p.mindense = md;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_link_phase_change(hid_t id, unsigned* mc, unsigned* md) {
    H5_TRY
    const PList& p = plOf(id);
    if (mc) {
        *mc = p.maxcompact;
    }
    if (md) {
        *md = p.mindense;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Pset_attr_phase_change(hid_t id, unsigned mc, unsigned md) {
    H5_TRY
    PList& p = plMut(id);
    checkPhases(mc, md);
    p.amaxcompact = mc;
    p.amindense = md;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_attr_phase_change(hid_t id, unsigned* mc, unsigned* md) {
    H5_TRY
    const PList& p = plOf(id);
    if (mc) {
        *mc = p.amaxcompact;
    }
    if (md) {
        *md = p.amindense;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Pset_est_link_info(hid_t id, unsigned, unsigned) {
    H5_TRY
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_local_heap_size_hint(hid_t id, size_t) {
    H5_TRY
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_obj_track_times(hid_t id, hbool_t t) {
    H5_TRY
    plMut(id).track_times = t;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_obj_track_times(hid_t id, hbool_t* t) {
    H5_TRY
    *t = plOf(id).track_times;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_copy_object(hid_t id, unsigned f) {
    H5_TRY
    plMut(id).copyflags = f;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_copy_object(hid_t id, unsigned* f) {
    H5_TRY
    *f = plOf(id).copyflags;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_layout(hid_t id, H5D_layout_t l) {
    H5_TRY
    plMut(id).dc.layout = l;
    return 0;
    H5_END(-1)
}
H5D_layout_t H5Pget_layout(hid_t id) {
    H5_TRY
    int l = plOf(id).dc.layout;
    return l < 0 ? H5D_CONTIGUOUS : (H5D_layout_t)l;
    H5_END(H5D_LAYOUT_ERROR)
}
herr_t H5Pset_virtual(hid_t id, hid_t vspace, const char* file, const char* dset, hid_t sspace) {
    H5_TRY
    PList& p = plMut(id);
    if (!file || !*file || !dset || !*dset) {
        fail("a virtual mapping needs the names of a file and a dataset");
    }
    VMap m;
    m.file = file;
    m.dset = dset;
    m.dst = space(vspace);
    m.src = space(sspace);
    p.dc.layout = H5D_VIRTUAL;
    p.dc.vmaps.push_back(m);
    return 0;
    H5_END(-1)
}
static const VMap& vmapOf(hid_t id, size_t i) {
    const PList& p = plOf(id);
    if (i >= p.dc.vmaps.size()) {
        fail("there is no virtual mapping %zu", i);
    }
    return p.dc.vmaps[i];
}
herr_t H5Pget_virtual_count(hid_t id, size_t* n) {
    H5_TRY
    *n = plOf(id).dc.vmaps.size();
    return 0;
    H5_END(-1)
}
hid_t H5Pget_virtual_vspace(hid_t id, size_t i) {
    H5_TRY
    return newSpace(vmapOf(id, i).dst);
    H5_END(-1)
}
hid_t H5Pget_virtual_srcspace(hid_t id, size_t i) {
    H5_TRY
    Shape s = vmapOf(id, i).src;
    bool stored = false;                      // the file does not keep the source's extent: the smallest one
    for (int d = 0; d < s.rank(); d++) {
        stored |= s.dims[d] != 0;
    }
    if (!stored && s.sel == SEL_HYPER) {
        for (const Slab& b : s.slabs) {
            for (int d = 0; d < s.rank(); d++) {
                const bool open = b.count[d] == H5S_UNLIMITED || b.block[d] == H5S_UNLIMITED;
                s.dims[d] = std::max<u64>(s.dims[d], b.start[d] + (open ? 1 : (b.count[d] - 1) * b.stride[d] + b.block[d]));
            }
        }
    }
    if (s.maxdims.size() != s.dims.size()) {
        s.maxdims = s.dims;
    }
    return newSpace(s);
    H5_END(-1)
}
ssize_t H5Pget_virtual_filename(hid_t id, size_t i, char* name, size_t size) {
    H5_TRY
    return putName(vmapOf(id, i).file, name, size);
    H5_END(-1)
}
ssize_t H5Pget_virtual_dsetname(hid_t id, size_t i, char* name, size_t size) {
    H5_TRY
    return putName(vmapOf(id, i).dset, name, size);
    H5_END(-1)
}
herr_t H5Pset_virtual_view(hid_t id, H5D_vds_view_t v) {
    H5_TRY
    plMut(id).vview = v == H5D_VDS_FIRST_MISSING ? 0 : 1;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_virtual_view(hid_t id, H5D_vds_view_t* v) {
    H5_TRY
    *v = plOf(id).vview ? H5D_VDS_LAST_AVAILABLE : H5D_VDS_FIRST_MISSING;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_virtual_printf_gap(hid_t id, hsize_t gap) {
    H5_TRY
    if (gap == H5S_UNLIMITED) {
        fail("the gap must be limited");
    }
    plMut(id).vgap = gap;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_virtual_printf_gap(hid_t id, hsize_t* gap) {
    H5_TRY
    *gap = plOf(id).vgap;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_virtual_prefix(hid_t id, const char* prefix) {
    H5_TRY
    plMut(id).vprefix = prefix ? prefix : "";
    return 0;
    H5_END(-1)
}
ssize_t H5Pget_virtual_prefix(hid_t id, char* prefix, size_t size) {
    H5_TRY
    return putName(plOf(id).vprefix, prefix, size);
    H5_END(-1)
}
herr_t H5Pset_chunk(hid_t id, int nd, const hsize_t dim[]) {
    H5_TRY
    PList& p = plMut(id);
    if (nd < 1 || nd > 32) {
        fail("invalid chunk rank");
    }
    p.chunk.assign(dim, dim + nd);
    for (int i = 0; i < nd; i++)
        if (!dim[i]) {
            fail("chunk dimensions must be positive");
        }
    p.dc.layout = 2;
    return 0;
    H5_END(-1)
}
int H5Pget_chunk(hid_t id, int mx, hsize_t dim[]) {
    H5_TRY
    const PList& p = plOf(id);
    if (p.dc.layout != 2) {
        fail("not a chunked storage layout");
    }
    for (int i = 0; i < mx && i < (int)p.chunk.size(); i++) {
        dim[i] = p.chunk[i];
    }
    return (int)p.chunk.size();
    H5_END(-1)
}
herr_t H5Pset_chunk_opts(hid_t id, unsigned o) {
    H5_TRY
    if (o) {
        fail("chunk options are not supported");
    }
    plMut(id);
    return 0;
    H5_END(-1)
}
herr_t H5Pget_chunk_opts(hid_t id, unsigned* o) {
    H5_TRY
    plOf(id);
    *o = 0;
    return 0;
    H5_END(-1)
}
static void addFilter(PList& p, int id, unsigned flags, size_t n, const unsigned* cd) {
    Filter f;
    f.id = (u16)id;
    f.flags = (u16)(flags & 1);
    for (size_t i = 0; i < n; i++) {
        f.cd.push_back(cd[i]);
    }
    if (id >= 256) {
        f.name = "";
    }
    for (size_t i = 0; i < p.dc.filters.size(); i++)
        if (p.dc.filters[i].id == id) {
            p.dc.filters[i] = f;
            return;
        }
    p.dc.filters.push_back(f);
    if (p.dc.layout != 2) {
        p.dc.layout = 2;
    }
}
herr_t H5Pset_deflate(hid_t id, unsigned level) {
    H5_TRY
    if (level > 9) {
        fail("invalid deflate level");
    }
    addFilter(plMut(id), 1, H5Z_FLAG_OPTIONAL, 1, &level);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_shuffle(hid_t id) {
    H5_TRY
    addFilter(plMut(id), 2, H5Z_FLAG_OPTIONAL, 0, nullptr);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_fletcher32(hid_t id) {
    H5_TRY
    addFilter(plMut(id), 3, H5Z_FLAG_MANDATORY, 0, nullptr);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_nbit(hid_t id) {
    H5_TRY
    addFilter(plMut(id), 5, H5Z_FLAG_OPTIONAL, 0, nullptr);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_scaleoffset(hid_t id, H5Z_SO_scale_type_t t, int f) {
    H5_TRY
    if (f < 0 || (t != H5Z_SO_FLOAT_DSCALE && t != H5Z_SO_INT)) {
        fail("invalid scale-offset method or factor");
    }
    unsigned cd[2] = {(unsigned)t, (unsigned)f};
    addFilter(plMut(id), 6, H5Z_FLAG_OPTIONAL, 2, cd);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_szip(hid_t id, unsigned mask, unsigned ppb) {
    H5_TRY
    if (!filterAvail(4)) {
        fail("the SZIP filter is not available");
    }
    unsigned cd[2] = {mask, ppb};
    addFilter(plMut(id), 4, H5Z_FLAG_OPTIONAL, 2, cd);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_filter(hid_t id, H5Z_filter_t f, unsigned flags, size_t n, const unsigned cd[]) {
    H5_TRY
    addFilter(plMut(id), f, flags, n, cd);
    return 0;
    H5_END(-1)
}
int H5Pget_nfilters(hid_t id) {
    H5_TRY
    return (int)plOf(id).dc.filters.size();
    H5_END(-1)
}
static const char* filterName(const Filter& f) {
    if (!f.name.empty()) {
        return f.name.c_str();
    }
    switch (f.id) {
        case 1:
            return "deflate";
        case 2:
            return "shuffle";
        case 3:
            return "fletcher32";
        case 4:
            return "szip";
        case 5:
            return "nbit";
        case 6:
            return "scaleoffset";
        case F_LZF:
            return "lzf";
        default:
            return "";
    }
}
static void filterOut(const Filter& f, unsigned* flags, size_t* n, unsigned cd[], size_t nl, char name[], unsigned* cfg) {
    if (flags) {
        *flags = f.flags;
    }
    if (n) {
        size_t m = std::min(*n, f.cd.size());
        for (size_t i = 0; i < m && cd; i++) {
            cd[i] = f.cd[i];
        }
        *n = f.cd.size();
    }
    if (name && nl) {
        putName(filterName(f), name, nl);
    }
    if (cfg && filterAvail(f.id)) {
        *cfg = H5Z_FILTER_CONFIG_ENCODE_ENABLED | H5Z_FILTER_CONFIG_DECODE_ENABLED;
    }
}
H5Z_filter_t H5Pget_filter2(hid_t id, unsigned i, unsigned* flags, size_t* n, unsigned cd[], size_t nl, char name[], unsigned* cfg) {
    H5_TRY
    const PList& p = plOf(id);
    if (i >= p.dc.filters.size()) {
        fail("filter index out of range");
    }
    filterOut(p.dc.filters[i], flags, n, cd, nl, name, cfg);
    return p.dc.filters[i].id;
    H5_END(H5Z_FILTER_ERROR)
}
H5Z_filter_t H5Pget_filter1(hid_t id, unsigned i, unsigned* flags, size_t* n, unsigned cd[], size_t nl, char name[]) {
    return H5Pget_filter2(id, i, flags, n, cd, nl, name, nullptr);
}
herr_t H5Pget_filter_by_id2(hid_t id, H5Z_filter_t fid, unsigned* flags, size_t* n, unsigned cd[], size_t nl, char name[], unsigned* cfg) {
    H5_TRY
    const PList& p = plOf(id);
    for (size_t i = 0; i < p.dc.filters.size(); i++)
        if (p.dc.filters[i].id == fid) {
            filterOut(p.dc.filters[i], flags, n, cd, nl, name, cfg);
            return 0;
        }
    fail("filter %d not in the pipeline", fid);
    H5_END(-1)
}
herr_t H5Pmodify_filter(hid_t id, H5Z_filter_t f, unsigned flags, size_t n, const unsigned cd[]) {
    H5_TRY
    PList& p = plMut(id);
    for (size_t i = 0; i < p.dc.filters.size(); i++)
        if (p.dc.filters[i].id == f) {
            addFilter(p, f, flags, n, cd);
            return 0;
        }
    fail("filter %d not in the pipeline", f);
    H5_END(-1)
}
herr_t H5Premove_filter(hid_t id, H5Z_filter_t f) {
    H5_TRY
    PList& p = plMut(id);
    std::vector<Filter> v;
    for (size_t i = 0; i < p.dc.filters.size(); i++)
        if (f != H5Z_FILTER_ALL && p.dc.filters[i].id != f) {
            v.push_back(p.dc.filters[i]);
        }
    p.dc.filters = v;
    return 0;
    H5_END(-1)
}
htri_t H5Pall_filters_avail(hid_t id) {
    H5_TRY
    const PList& p = plOf(id);
    for (size_t i = 0; i < p.dc.filters.size(); i++)
        if (!filterAvail(p.dc.filters[i].id)) {
            return 0;
        }
    return 1;
    H5_END(-1)
}
herr_t H5Pset_fill_value(hid_t id, hid_t tid, const void* v) {
    H5_TRY
    PList& p = plMut(id);
    if (!v) {
        p.dc.fill.clear();
        p.dc.filltype.reset();
        p.dc.nofill = true;
        return 0;
    }
    p.dc.nofill = false;
    TypeP t = typeOf(tid);
    p.dc.fill.assign((const u8*)v, (const u8*)v + t->size);
    p.dc.filltype = clone(t);
    return 0;
    H5_END(-1)
}
herr_t H5Pget_fill_value(hid_t id, hid_t tid, void* v) {
    H5_TRY
    const PList& p = plOf(id);
    TypeP t = typeOf(tid);
    if (p.dc.fill.empty()) {
        memset(v, 0, t->size);
        return 0;
    }
    Conv c;
    c.run(*p.dc.filltype, p.dc.fill.data(), *t, (u8*)v, 1);
    return 0;
    H5_END(-1)
}
herr_t H5Pfill_value_defined(hid_t id, H5D_fill_value_t* st) {
    H5_TRY
    const DCreate& d = plOf(id).dc;
    *st = d.nofill ? H5D_FILL_VALUE_UNDEFINED : (d.fill.empty() ? H5D_FILL_VALUE_DEFAULT : H5D_FILL_VALUE_USER_DEFINED);
    return 0;
    H5_END(-1)
}
herr_t H5Pset_alloc_time(hid_t id, H5D_alloc_time_t a) {
    H5_TRY
    plMut(id).dc.alloct = a;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_alloc_time(hid_t id, H5D_alloc_time_t* a) {
    H5_TRY
    const PList& p = plOf(id);
    int t = p.dc.alloct;
    if (!t) {
        t = p.dc.layout == 2 ? H5D_ALLOC_TIME_INCR : (p.dc.layout == 0 ? H5D_ALLOC_TIME_EARLY : H5D_ALLOC_TIME_LATE);
    }
    *a = (H5D_alloc_time_t)t;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_fill_time(hid_t id, H5D_fill_time_t t) {
    H5_TRY
    plMut(id).dc.fillt = t;
    return 0;
    H5_END(-1)
}
herr_t H5Pget_fill_time(hid_t id, H5D_fill_time_t* t) {
    H5_TRY
    *t = (H5D_fill_time_t)plOf(id).dc.fillt;
    return 0;
    H5_END(-1)
}
herr_t H5Pset_external(hid_t, const char*, off_t, hsize_t) {
    H5_TRY
    fail("external storage is not supported");
    H5_END(-1)
}
int H5Pget_external_count(hid_t id) {
    H5_TRY
    plOf(id);
    return 0;
    H5_END(-1)
}

/* ================================================================ H5R */
herr_t H5Rcreate(void* ref, hid_t loc, const char* name, H5R_type_t type, hid_t sid) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = nodeAt(loc, name, f, e);
    if (type == H5R_OBJECT) {
        putle((u8*)ref, n->addr, 8);
        return 0;
    }
    if (type != H5R_DATASET_REGION) {
        fail("unsupported reference type");
    }
    if (!f->rw) {
        fail("region references need write access (they live in the global heap)");
    }
    if (n->kind() != N_DATASET) {
        fail("region references must point to a dataset");
    }
    Wr w;
    w.addr(n->addr);
    Bytes s = encodeSel(space(sid));
    w.raw(s.data(), s.size());
    u64 col;
    u32 idx;
    f->gput(w.b.data(), w.size(), col, idx);
    putle((u8*)ref, col, 8);
    putle((u8*)ref + 8, idx, 4);
    return 0;
    H5_END(-1)
}
static NodeP derefNode(hid_t loc, H5R_type_t type, const void* ref, File*& f, Ent*& e, Bytes* region = nullptr) {
    NodeP n;
    e = &locOf(loc, f, n);
    u64 addr;
    if (type == H5R_OBJECT) {
        addr = getle((const u8*)ref, 8);
    } else if (type == H5R_DATASET_REGION) {
        u64 col = getle((const u8*)ref, 8);
        u32 idx = (u32)getle((const u8*)ref + 8, 4);
        Bytes b = f->gget(col, idx);
        if (b.size() < (size_t)f->so) {
            fail("invalid region reference");
        }
        addr = getle(b.data(), f->so);
        if (region) {
            region->assign(b.begin() + f->so, b.end());
        }
    } else {
        fail("unsupported reference type");
    }
    if (addr == 0 || addr == UNDEF) {
        fail("null reference");
    }
    return f->node(addr);
}
hid_t H5Rdereference2(hid_t obj, hid_t, H5R_type_t type, const void* ref) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = derefNode(obj, type, ref, f, e);
    return openNode(e->file, n, pathOf(f, n->addr));
    H5_END(-1)
}
hid_t H5Rdereference1(hid_t obj, H5R_type_t type, const void* ref) {
    return H5Rdereference2(obj, H5P_DEFAULT, type, ref);
}
hid_t H5Rget_region(hid_t ds, H5R_type_t type, const void* ref) {
    H5_TRY
    if (type != H5R_DATASET_REGION) {
        fail("not a region reference");
    }
    File* f;
    Ent* e;
    Bytes sel;
    NodeP n = derefNode(ds, type, ref, f, e, &sel);
    DatasetP d = datasetOf(f, n);
    Shape s = extentOf(d->space);
    Rd r(sel.data(), sel.size());
    decodeSel(r, s);
    return newSpace(s);
    H5_END(-1)
}
herr_t H5Rget_obj_type2(hid_t id, H5R_type_t type, const void* ref, H5O_type_t* ot) {
    H5_TRY
    File* f;
    Ent* e;
    *ot = otype(*derefNode(id, type, ref, f, e));
    return 0;
    H5_END(-1)
}
H5G_obj_t H5Rget_obj_type1(hid_t id, H5R_type_t type, const void* ref) {
    H5O_type_t t;
    if (H5Rget_obj_type2(id, type, ref, &t) < 0) {
        return H5G_UNKNOWN;
    }
    return t == H5O_TYPE_GROUP ? H5G_GROUP : t == H5O_TYPE_DATASET ? H5G_DATASET : t == H5O_TYPE_NAMED_DATATYPE ? H5G_TYPE : H5G_UNKNOWN;
}
ssize_t H5Rget_name(hid_t loc, H5R_type_t type, const void* ref, char* name, size_t size) {
    H5_TRY
    File* f;
    Ent* e;
    NodeP n = derefNode(loc, type, ref, f, e);
    return putName(pathOf(f, n->addr), name, size);
    H5_END(-1)
}

/* ================================================================ H5Z */
htri_t H5Zfilter_avail(H5Z_filter_t id) {
    return filterAvail((u16)id) ? 1 : 0;
}
herr_t H5Zget_filter_info(H5Z_filter_t id, unsigned* flags) {
    H5_TRY
    if (!filterAvail((u16)id)) {
        fail("filter %d is not available", id);
    }
    if (flags) {
        *flags = H5Z_FILTER_CONFIG_ENCODE_ENABLED | H5Z_FILTER_CONFIG_DECODE_ENABLED;
    }
    return 0;
    H5_END(-1)
}
herr_t H5Zregister(const void* cls) {
    H5_TRY
    const H5Z_class2_t* c = (const H5Z_class2_t*)cls;
    if (!c || !c->filter) {
        fail("invalid filter class");
    }
    registerFilter((u16)c->id, c->name, (FilterFn)c->filter);
    return 0;
    H5_END(-1)
}
herr_t H5Zunregister(H5Z_filter_t id) {
    H5_TRY
    registerFilter((u16)id, "", nullptr);
    return 0;
    H5_END(-1)
}

/* ================================================================ H5E */
herr_t H5Eset_auto2(hid_t, H5E_auto2_t func, void* data) {
    g_efunc = func;
    g_edata = data;
    return 0;
}
herr_t H5Eget_auto2(hid_t, H5E_auto2_t* func, void** data) {
    if (func) {
        *func = g_efunc;
    }
    if (data) {
        *data = g_edata;
    }
    return 0;
}
herr_t H5Eprint2(hid_t, FILE* fp) {
    if (!fp) {
        fp = stderr;
    }
    if (g_estack.empty()) {
        return 0;
    }
    fprintf(fp, "NeoH5-DIAG: Error detected in NeoH5 (%s):\n", H5_VERS_INFO);
    for (size_t i = 0; i < g_estack.size(); i++) {
        fprintf(fp, "  #%03zu: %s(): %s\n", i, g_estack[i].func.c_str(), g_estack[i].desc.c_str());
    }
    return 0;
}
herr_t H5Eclear2(hid_t) {
    g_estack.clear();
    return 0;
}
herr_t H5Ewalk2(hid_t, H5E_direction_t, H5E_walk2_t func, void* data) {
    for (size_t i = 0; i < g_estack.size(); i++) {
        H5E_error2_t e;
        e.cls_id = H5E_ERR_CLS;
        e.maj_num = 1;
        e.min_num = 1;
        e.line = 0;
        e.func_name = g_estack[i].func.c_str();
        e.file_name = "neoh5";
        e.desc = g_estack[i].desc.c_str();
        if (func((unsigned)i, &e, data)) {
            break;
        }
    }
    return 0;
}
/* there is one error stack, which H5E_DEFAULT also names */
static void checkStack(hid_t id) {
    if (id != H5E_DEFAULT && id != H5Eget_current_stack()) {
        fail("not an error stack");
    }
}
ssize_t H5Eget_msg(hid_t id, H5E_type_t* type, char* msg, size_t size) {
    H5_TRY
    if (id != 1) {              /* the number that H5Ewalk2 reports */
        checkStack(id);
    }
    if (type) {
        *type = H5E_MAJOR;
    }
    std::string s = g_estack.empty() ? "" : g_estack.back().desc;
    return putName(s, msg, size);
    H5_END(-1)
}
hid_t H5Eget_current_stack(void) {
    return (hid_t)((13LL << 40) | 1);
}
herr_t H5Eclose_stack(hid_t id) {
    H5_TRY
    checkStack(id);
    return 0;
    H5_END(-1)
}
ssize_t H5Eget_num(hid_t id) {
    H5_TRY
    checkStack(id);
    return (ssize_t)g_estack.size();
    H5_END(-1)
}
const char* neoh5_H5Elast(void) {
    return g_err.c_str();
}

/* ================================================================ H5DS */
static herr_t setStrAttr(hid_t obj, const char* name, const char* val) {
    hid_t t = H5Tcopy(H5T_C_S1);
    H5Tset_size(t, strlen(val) + 1);
    hid_t s = H5Screate(H5S_SCALAR);
    if (H5Aexists(obj, name) > 0) {
        H5Adelete(obj, name);
    }
    hid_t a = H5Acreate2(obj, name, t, s, H5P_DEFAULT, H5P_DEFAULT);
    herr_t r = a < 0 ? -1 : H5Awrite(a, t, val);
    if (a >= 0) {
        H5Aclose(a);
    }
    H5Sclose(s);
    H5Tclose(t);
    return r;
}
static std::string getStrAttr(hid_t obj, const char* name) {
    if (H5Aexists(obj, name) <= 0) {
        return "";
    }
    hid_t a = H5Aopen(obj, name, H5P_DEFAULT);
    hid_t ft = H5Aget_type(a);
    std::string out;
    if (H5Tis_variable_str(ft) > 0) {
        char* p = nullptr;
        hid_t mt = H5Tcopy(H5T_C_S1);
        H5Tset_size(mt, H5T_VARIABLE);
        H5Aread(a, mt, &p);
        if (p) {
            out = p;
            free(p);
        }
        H5Tclose(mt);
    } else {
        size_t n = H5Tget_size(ft);
        std::vector<char> b(n + 1, 0);
        hid_t mt = H5Tcopy(H5T_C_S1);
        H5Tset_size(mt, n + 1);
        H5Aread(a, mt, b.data());
        out = b.data();
        H5Tclose(mt);
    }
    H5Tclose(ft);
    H5Aclose(a);
    return out;
}
herr_t H5DSset_scale(hid_t ds, const char* name) {
    H5_TRY
    if (setStrAttr(ds, "CLASS", "DIMENSION_SCALE") < 0) {
        return -1;
    }
    if (name && setStrAttr(ds, "NAME", name) < 0) {
        return -1;
    }
    return 0;
    H5_END(-1)
}
htri_t H5DSis_scale(hid_t ds) {
    H5_TRY
    ent(ds, NH5_DATASET);
    return getStrAttr(ds, "CLASS") == "DIMENSION_SCALE";
    H5_END(-1)
}
static std::vector<std::vector<u64> > dimList(hid_t did, int rank) {
    std::vector<std::vector<u64> > v(rank);
    if (H5Aexists(did, "DIMENSION_LIST") <= 0) {
        return v;
    }
    hid_t a = H5Aopen(did, "DIMENSION_LIST", H5P_DEFAULT);
    hid_t mt = H5Tvlen_create(H5T_STD_REF_OBJ);
    std::vector<hvl_t> b(rank);
    H5Aread(a, mt, b.data());
    for (int i = 0; i < rank; i++) {
        for (size_t k = 0; k < b[i].len; k++) {
            v[i].push_back(((hobj_ref_t*)b[i].p)[k]);
        }
        free(b[i].p);
    }
    H5Tclose(mt);
    H5Aclose(a);
    return v;
}
/* write an attribute with a value for each dimension, in place if there is one already */
static herr_t putPerDim(hid_t did, const char* name, hid_t t, int rank, const void* v) {
    hid_t a;
    if (H5Aexists(did, name) > 0) {
        a = H5Aopen(did, name, H5P_DEFAULT);
    } else {
        hsize_t n = rank;
        hid_t s = H5Screate_simple(1, &n, nullptr);
        a = H5Acreate2(did, name, t, s, H5P_DEFAULT, H5P_DEFAULT);
        H5Sclose(s);
    }
    const herr_t r = a < 0 ? -1 : H5Awrite(a, t, v);
    if (a >= 0) {
        H5Aclose(a);
    }
    H5Tclose(t);
    return r;
}

static herr_t putDimList(hid_t did, const std::vector<std::vector<u64> >& v) {
    bool any = false;
    std::vector<hvl_t> b(v.size());
    for (size_t i = 0; i < v.size(); i++) {
        any |= !v[i].empty();
        b[i].len = v[i].size();
        b[i].p = (void*)v[i].data();
    }
    if (!any) {
        return H5Aexists(did, "DIMENSION_LIST") > 0 ? H5Adelete(did, "DIMENSION_LIST") : 0;
    }
    return putPerDim(did, "DIMENSION_LIST", H5Tvlen_create(H5T_STD_REF_OBJ), (int)v.size(), b.data());
}
struct RefEnt {
    hobj_ref_t ds;
    int dim;
};
static hid_t refListType() {
    hid_t t = H5Tcreate(H5T_COMPOUND, sizeof(RefEnt));
    H5Tinsert(t, "dataset", offsetof(RefEnt, ds), H5T_STD_REF_OBJ);
    H5Tinsert(t, "dimension", offsetof(RefEnt, dim), H5T_NATIVE_INT);
    return t;
}
static std::vector<RefEnt> refList(hid_t dsid) {
    std::vector<RefEnt> v;
    if (H5Aexists(dsid, "REFERENCE_LIST") <= 0) {
        return v;
    }
    hid_t a = H5Aopen(dsid, "REFERENCE_LIST", H5P_DEFAULT);
    hid_t s = H5Aget_space(a);
    v.resize((size_t)H5Sget_simple_extent_npoints(s));
    hid_t t = refListType();
    H5Aread(a, t, v.data());
    H5Tclose(t);
    H5Sclose(s);
    H5Aclose(a);
    return v;
}
static herr_t putRefList(hid_t dsid, const std::vector<RefEnt>& v) {
    if (H5Aexists(dsid, "REFERENCE_LIST") > 0 && H5Adelete(dsid, "REFERENCE_LIST") < 0) {
        return -1;
    }
    return v.empty() ? 0 : putPerDim(dsid, "REFERENCE_LIST", refListType(), (int)v.size(), v.data());
}
static u64 addrOfId(hid_t id) {
    File* f;
    NodeP n;
    locOf(id, f, n);
    return n->addr;
}
static int rankOf(hid_t did) {
    return ent(did, NH5_DATASET)->ds->space.rank();
}
herr_t H5DSattach_scale(hid_t did, hid_t dsid, unsigned idx) {
    H5_TRY
    int r = rankOf(did);
    if ((int)idx >= r) {
        fail("dimension index out of range");
    }
    if (addrOfId(did) == addrOfId(dsid)) {
        fail("a dataset cannot be its own dimension scale");
    }
    std::vector<std::vector<u64> > dl = dimList(did, r);
    u64 sa = addrOfId(dsid);
    if (std::find(dl[idx].begin(), dl[idx].end(), sa) == dl[idx].end()) {
        dl[idx].push_back(sa);
    }
    if (putDimList(did, dl) < 0) {
        return -1;
    }
    std::vector<RefEnt> rl = refList(dsid);
    RefEnt re = {addrOfId(did), (int)idx};
    bool have = false;
    for (size_t i = 0; i < rl.size(); i++) {
        have |= rl[i].ds == re.ds && rl[i].dim == re.dim;
    }
    if (!have) {
        rl.push_back(re);
    }
    if (putRefList(dsid, rl) < 0) {
        return -1;
    }
    return H5DSis_scale(dsid) ? 0 : setStrAttr(dsid, "CLASS", "DIMENSION_SCALE");
    H5_END(-1)
}
herr_t H5DSdetach_scale(hid_t did, hid_t dsid, unsigned idx) {
    H5_TRY
    int r = rankOf(did);
    std::vector<std::vector<u64> > dl = dimList(did, r);
    u64 sa = addrOfId(dsid), da = addrOfId(did);
    if ((int)idx >= r) {
        fail("dimension index out of range");
    }
    dl[idx].erase(std::remove(dl[idx].begin(), dl[idx].end(), sa), dl[idx].end());
    if (putDimList(did, dl) < 0) {
        return -1;
    }
    std::vector<RefEnt> rl = refList(dsid), keep;
    for (size_t i = 0; i < rl.size(); i++)
        if (!(rl[i].ds == da && rl[i].dim == (int)idx)) {
            keep.push_back(rl[i]);
        }
    return putRefList(dsid, keep);
    H5_END(-1)
}
htri_t H5DSis_attached(hid_t did, hid_t dsid, unsigned idx) {
    H5_TRY
    std::vector<std::vector<u64> > dl = dimList(did, rankOf(did));
    if (idx >= dl.size()) {
        fail("dimension index out of range");
    }
    u64 sa = addrOfId(dsid);
    return std::find(dl[idx].begin(), dl[idx].end(), sa) != dl[idx].end();
    H5_END(-1)
}
int H5DSget_num_scales(hid_t did, unsigned dim) {
    H5_TRY
    std::vector<std::vector<u64> > dl = dimList(did, rankOf(did));
    if (dim >= dl.size()) {
        fail("dimension index out of range");
    }
    return (int)dl[dim].size();
    H5_END(-1)
}
herr_t H5DSset_label(hid_t did, unsigned idx, const char* label) {
    H5_TRY
    int r = rankOf(did);
    if ((int)idx >= r) {
        fail("dimension index out of range");
    }
    std::vector<char*> lab(r, nullptr);
    hid_t t = H5Tcopy(H5T_C_S1);
    H5Tset_size(t, H5T_VARIABLE);
    if (H5Aexists(did, "DIMENSION_LABELS") > 0) {
        hid_t a = H5Aopen(did, "DIMENSION_LABELS", H5P_DEFAULT);
        H5Aread(a, t, lab.data());
        H5Aclose(a);
    }
    std::vector<const char*> ptr(r);
    for (int i = 0; i < r; i++) {
        ptr[i] = i == (int)idx ? label : (lab[i] ? lab[i] : "");
    }
    const herr_t ret = putPerDim(did, "DIMENSION_LABELS", t, r, ptr.data());
    for (char* p : lab) {
        free(p);
    }
    return ret;
    H5_END(-1)
}
ssize_t H5DSget_label(hid_t did, unsigned idx, char* label, size_t size) {
    H5_TRY
    int r = rankOf(did);
    if ((int)idx >= r) {
        fail("dimension index out of range");
    }
    if (H5Aexists(did, "DIMENSION_LABELS") <= 0) {
        return putName("", label, size);
    }
    std::vector<char*> lab(r, nullptr);
    hid_t t = H5Tcopy(H5T_C_S1);
    H5Tset_size(t, H5T_VARIABLE);
    hid_t a = H5Aopen(did, "DIMENSION_LABELS", H5P_DEFAULT);
    hid_t ft = H5Aget_type(a);
    std::string out;
    if (H5Tis_variable_str(ft) > 0) {
        H5Aread(a, t, lab.data());
        out = lab[idx] ? lab[idx] : "";
        for (int i = 0; i < r; i++) {
            free(lab[i]);
        }
    } else {
        size_t n = H5Tget_size(ft);
        std::vector<char> b(n * r + 1, 0);
        H5Aread(a, ft, b.data());
        out = std::string(&b[idx * n], strnlen(&b[idx * n], n));
    }
    H5Tclose(ft);
    H5Aclose(a);
    H5Tclose(t);
    return putName(out, label, size);
    H5_END(-1)
}
ssize_t H5DSget_scale_name(hid_t did, char* name, size_t size) {
    H5_TRY
    fileOf(did);
    return putName(getStrAttr(did, "NAME"), name, size);
    H5_END(-1)
}
herr_t H5DSiterate_scales(hid_t did, unsigned dim, int* idx, H5DS_iterate_t visitor, void* data) {
    H5_TRY
    std::vector<std::vector<u64> > dl = dimList(did, rankOf(did));
    if (dim >= dl.size()) {
        fail("dimension index out of range");
    }
    int i = idx ? *idx : 0;
    herr_t r = 0;
    for (; i < (int)dl[dim].size(); i++) {
        hid_t s = H5Rdereference2(did, H5P_DEFAULT, H5R_OBJECT, &dl[dim][i]);
        r = visitor(did, dim, s, data);
        H5Dclose(s);
        if (r) {
            break;
        }
    }
    if (idx) {
        *idx = i;
    }
    return r;
    H5_END(-1)
}

} // extern "C"
