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
};

struct JFile;

bool isJData(const std::string& path);              // BJData by its first bytes
bool jdOpen(File* f);                               // false: not BJData; else f's root is set
NodeP jdNode(File* f, u64 addr);                    // the object whose value is at addr
Bytes jdHeap(File* f, u64 at, u32 n);               // the bytes of an element of variable length
void jdLoad(Dataset& d);                            // type, space and storage from the node's array
void jdReady(Dataset& d);                           // inline data made, before the first read

} // namespace nh5
#endif
