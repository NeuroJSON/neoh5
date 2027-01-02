#!/bin/sh
# Build NeoH5 for WebAssembly with Emscripten: em++ on the PATH, or, with the argument docker, the image
# emscripten/emsdk. What is made, in bindings/wasm/dist:
#   neoh5.js, neoh5.wasm        one thread: every web page, and Node.js 18 or later
#   neoh5-mt.js, neoh5-mt.wasm  threads: Node.js, and pages that are cross-origin isolated
#   neoh5-api.js                the JavaScript interface over either
# Settings: VARIANTS="st mt" (which of the two), OPT=-O3 (-Oz makes smaller files), JOBS=8
# Copyright (C) 2026 Qianqian Fang <q.fang at neu.edu>
# SPDX-License-Identifier: BSD-3-Clause OR GPL-3.0-or-later
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
if [ "$1" = docker ]; then
    exec docker run --rm -u "$(id -u):$(id -g)" -e VARIANTS -e OPT -e JOBS -e EM_CACHE=/tmp/emcache -v "$root":/src -w /src \
        "emscripten/emsdk:${EMSDK_VERSION:-7.0.5}" sh bindings/wasm/build.sh
fi
cd "$root"
opt=${OPT:--O3}
src="src/file.cpp src/dtype.cpp src/space.cpp src/group.cpp src/filters.cpp src/dataset.cpp src/virtual.cpp src/jdata.cpp
     src/jdwrite.cpp src/capi.cpp src/h5api.cpp src/jdai/deflate.cpp src/jdai/threads.cpp src/jdai/zstd.cpp"
# the native C API, and what the JavaScript interface takes from the HDF5-compatible one
exports=$(grep -oE '^NH5API [^(]*\bnh5_[a-z0-9_]+\(' include/neoh5.h | sed -E 's/.*\b(nh5_[a-z0-9_]+)\($/_\1/' | sort -u | tr '\n' ',')
exports="${exports}_neoh5_H5Ocopy,_neoh5_H5Dget_offset,_neoh5_H5Dget_chunk_info_by_coord,_neoh5_H5Tget_member_value,_neoh5_H5Eset_auto2,_malloc,_free"
out=bindings/wasm/dist
mkdir -p $out
for v in ${VARIANTS:-st mt}; do
    obj=build/wasm/$v$opt
    mkdir -p "$obj"
    name=neoh5 make=createNeoH5 thread=
    if [ "$v" = mt ]; then name=neoh5-mt make=createNeoH5Mt thread=-pthread; fi
    flags="$opt -fwasm-exceptions -msimd128 -msse2 $thread"
    for f in $src; do echo "$f"; done | xargs -P "${JOBS:-8}" -I{} sh -c '
        em++ -std=c++11 -Wall -Wextra '"$flags"' -Iinclude -Isrc -Isrc/jdai/include -DNEOH5_BUILD -Djdai=neoh5_jdai \
            -c {} -o '"$obj"'/$(echo {} | tr / _).o'
    link="-sMODULARIZE=1 -sEXPORT_NAME=$make -sENVIRONMENT=web,worker,node -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB
          -sSTACK_SIZE=1MB -sFORCE_FILESYSTEM=1 -lnodefs.js -sEXPORTED_FUNCTIONS=$exports
          -sEXPORTED_RUNTIME_METHODS=FS,NODEFS,wasmMemory"
    if [ "$v" = mt ]; then
        link="$link -sPTHREAD_POOL_SIZE=Math.min(8,(globalThis.navigator||{}).hardwareConcurrency||4) -sPTHREAD_POOL_SIZE_STRICT=0 -Wno-pthreads-mem-growth"
    fi
    em++ $flags $link "$obj"/*.o -o $out/$name.js
done
cp bindings/wasm/neoh5-api.js $out/
ls -l $out
