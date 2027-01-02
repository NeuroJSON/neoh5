/*
 * NeoH5 - JData documents in BJData (.pmat and similar files), shown as HDF5 objects
 * Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
 * SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
 */
#ifndef NEOH5_JDATA_HPP
#define NEOH5_JDATA_HPP

#include "nh5.hpp"

namespace nh5 {

/* The array behind a dataset node. Its elements, in the row-major order of space, are at addr in the
 * file, or come from make(), or tile by tile from tile(): coordinates of a tile in the grid of cdims
 * -> all elements of a full tile; false: a tile never written. */
struct JArray {
    TypeP type;                         // file layout; ids of variable-length data as in jdHeap
    Shape space;
    u64 addr = UNDEF;
    std::function<Bytes()> make;
    std::vector<u64> cdims;
    std::function<bool(const std::vector<u64>&, Bytes&)> tile;
    bool chunked = false;               // cdims are the file's own chunks, not only a way to read it
    std::function<void(std::map<std::vector<u64>, Chunk>&)> places;   // of those chunks
    std::vector<Filter> filters;
    Bytes fill;
    u64 stored = 0;                     // bytes in the file
    bool made = false;                  // make() was called: its result is the dataset's inline data
    bool native = false;                // its chunks are as jdPack makes them, and can be used as they are
};

struct JFile;

bool isJData(const std::string& path);              // BJData by its first bytes
bool jdOpen(File* f);                               // false: not BJData; else f's root is set
NodeP jdNode(File* f, u64 addr);                    // the object whose value is at addr
const u8* jdHeap(File* f, u64 at, u32 n, Bytes& own);   // the bytes of an element of variable length
void jdLoad(Dataset& d);                            // type, space and storage from the node's array
void jdReady(Dataset& d);                           // inline data made, before the first read

Bytes jdAll(File* f, JArray& a);                    // all elements, in the order of its space

/* ---- writing (jdwrite.cpp) ----
 * A document that is new or can be changed has its objects in memory, as the nodes an HDF5 file would
 * have; only arrays of many megabytes go to the file at once. File::flush writes the document around
 * them. Until then, an address below JD_NODE is a place in the file, one from JD_MEM in memory. */
const u64 JD_NODE = 1ull << 60, JD_MEM = 1ull << 61;

bool jdName(const std::string& path);               // a new file of this name is a JData document
void jdCreate(File* f);
void jdEdit(File* f);                               // after jdOpen
u64 jdNewId(File* f);                               // the address of a new node
/* infile: in the file, if it is large; next: right after the last one, as the next part of an array */
u64 jdAlloc(File* f, u64 n, bool infile = false, bool next = false);
void jdFree(File* f, u64 a);
u8* jdMem(File* f, u64 a, u64 n, bool change = false);      // null: in the file
bool jdInFile(File* f, u64 n);                      // whether jdAlloc puts n bytes of numbers in the file
u64 jdText(File* f, const u8* p, size_t n);         // a copy that stays until the file is closed
TypeP jdStorage(const TypeP& t);                    // the type as it is stored; an error when it cannot be
bool jdPlain(const Type& t);                        // stored as it is in memory
bool jdNumber(const Type& t);                       // one number
void jdCheckAttr(Node& o, const Attr& a);           // an error when o cannot have it
std::vector<Filter> jdFilters(const std::vector<Filter>& v, const Type& t);
/* a chunk to and from its stored form. Chunk::mask: 0 compressed, 1 as it is */
bool jdAsIs(const Dataset& d, const std::vector<u64>& sc);      // jdPack leaves this chunk alone
void jdPack(const Dataset& d, const std::vector<u64>& sc, Bytes& raw, Chunk& c);
const u8* jdUnpack(const Dataset& d, const Chunk& c, Bytes& tmp);
/* the elements of a full chunk that lie within the dataset -> their bytes */
u64 jdClip(const Dataset& d, const std::vector<u64>& sc, const u8* full, u8* out, std::vector<u64>& ext);
void jdAdopt(Dataset& d);                           // an array of the document becomes one of its own, to be changed
void jdFlush(File* f, bool closing);
void jdSpill(File* f);                              // chunks go to the file when there are many in memory

} // namespace nh5
#endif
