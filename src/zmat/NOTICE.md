# Code in src/zmat

zmatlib.c and zmatlib.h are Copyright (c) 2019-2026 Qianqian Fang and are available under
BSD-3-Clause OR GPL-3.0-or-later, at your option (LICENSE-BSD.txt and LICENSE-GPL.txt in the
repository root). The gzip framing used without zlib is written from RFC 1952 and the base64
functions from RFC 4648.

| Part | Where | Copyright | License |
|---|---|---|---|
| miniz 3.1.0 | miniz.c, miniz.h | Rich Geldreich and others; PNG writer by Alex Evans | MIT (notices in miniz.c) AND Unlicense (end of miniz.h) AND public domain (the PNG writer) |

The other names in zmatlib.h (zlib, LZ4, LZMA, easylzma, Blosc, zstd) are libraries zmat can
link against; their code is not in these files.
