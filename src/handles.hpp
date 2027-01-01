/*
 * NeoH5 - handle table shared by the native and the HDF5-compatible APIs
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#ifndef NEOH5_HANDLES_HPP
#define NEOH5_HANDLES_HPP

#include "nh5.hpp"
#include "../include/neoh5.h"

namespace nh5 {

/* property list: one bag of settings for every class */
struct PList {
    int cls = 0;                      // see PCLS_* in h5api.cpp
    DCreate dc;                       // dataset creation
    std::vector<u64> chunk;
    u64 userblock = 0;
    int libver_lo = 0, libver_hi = 2;
    bool mkparents = false;           // link creation
    int cset = 0;
    int linkorder = 0;                // creation order of links: 1 tracked, 2 indexed
    bool track_times = true;
    int fclose = 0;
    size_t sizes_o = 8, sizes_l = 8;
    int symk_i = 16, symk_l = 4, istorek = 32;
    unsigned copyflags = 0;
    size_t rdcc_nslots = 521, rdcc_nbytes = 1 << 20;
    double rdcc_w0 = 0.75;
    size_t sieve = 64 * 1024, buffer = 1 << 20;
    u64 align_th = 1, align = 1;
    int driver = 0;                   // 0 sec2, 1 core, 2 stdio
    size_t core_inc = 1 << 20;
    bool core_backing = true;
    unsigned maxcompact = 8, mindense = 6, amaxcompact = 8, amindense = 6;
    int vview = 1;                    // virtual datasets: dataset access
    u64 vgap = 0;
    std::string vprefix;
};

struct AttrRef {
    NodeP node;
    std::string name;
};

struct Ent {
    int kind = 0;
    int refc = 1;
    FileP file;
    NodeP node;
    DatasetP ds;
    TypeP type;
    std::shared_ptr<Shape> shape;
    std::shared_ptr<AttrRef> attr;
    std::shared_ptr<PList> pl;
    std::string path;                 // name used to reach the object
    unsigned intent = 0;
};

extern thread_local std::string g_err;
extern bool g_errprint;

nh5_t newId(int kind, const Ent& e);
Ent* ent(nh5_t id, int kind = 0);       // throws if not valid / wrong kind
bool valid(nh5_t id);
int release(nh5_t id);
TypeP typeOf(nh5_t id);                 // predefined or registered type
int kindOf(nh5_t id);
void forEachId(const std::function<void(nh5_t, Ent&)>& fn);

/* shared operations */
FileP createFile(const std::string& path, bool excl, u64 userblock);
Ent& locOf(nh5_t loc, File*& f, NodeP& n);  // file/group/dataset/type handle -> node
/* f becomes the parent's file, another one after an external link */
NodeP mkgroups(File*& f, NodeP from, const std::string& path, bool parents, std::string& leaf, NodeP& parent);
nh5_t openNode(const FileP& f, const NodeP& n, const std::string& path);
std::string joinPath(const std::string& base, const std::string& rel);
TypeP mtypeOfFile(const TypeP& ft);    // memory layout copy, never locked
void setError(const char* where, const std::exception& e);

#define NH5_TRY try {
#define NH5_CATCH(where, bad) } catch (std::exception& e) { setError(where, e); return bad; }

} // namespace nh5
#endif
